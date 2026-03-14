#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pwd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static int g_server_fd = -1;
static char g_socket_path[sizeof(((struct sockaddr_un *)0)->sun_path)] = {0};
static char g_client_path[1024] = {0};
static uid_t g_target_uid = 0;
static gid_t g_target_gid = 0;

static bool is_valid_command(const char *command) {
  return strcmp(command, "status") == 0 ||
         strcmp(command, "max") == 0 ||
         strcmp(command, "auto") == 0 ||
         strcmp(command, "turbo") == 0 ||
         strcmp(command, "normal") == 0;
}

static void cleanup(void) {
  if (g_server_fd >= 0) {
    close(g_server_fd);
  }
  if (g_socket_path[0] != '\0') {
    unlink(g_socket_path);
  }
}

static void on_signal(int signo) {
  (void)signo;
  cleanup();
  _exit(0);
}

static int setup_server(void) {
  struct sockaddr_un addr = {0};
  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0) {
    return -1;
  }

  unlink(g_socket_path);

  addr.sun_family = AF_UNIX;
  snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", g_socket_path);
  if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
    close(fd);
    return -1;
  }

  if (chown(g_socket_path, g_target_uid, g_target_gid) != 0) {
    close(fd);
    unlink(g_socket_path);
    return -1;
  }

  if (chmod(g_socket_path, 0600) != 0) {
    close(fd);
    unlink(g_socket_path);
    return -1;
  }

  if (listen(fd, 16) != 0) {
    close(fd);
    unlink(g_socket_path);
    return -1;
  }

  return fd;
}

static void serve_client(int client_fd) {
  char command[64] = {0};
  size_t used = 0;
  while (used + 1 < sizeof(command)) {
    ssize_t n = read(client_fd, command + used, 1);
    if (n <= 0) {
      return;
    }
    if (command[used] == '\n') {
      command[used] = '\0';
      break;
    }
    used += (size_t)n;
  }

  if (!is_valid_command(command)) {
    dprintf(client_fd, "EXIT 2\ninvalid command\n");
    return;
  }

  int pipefd[2];
  if (pipe(pipefd) != 0) {
    dprintf(client_fd, "EXIT 1\npipe failed: %s\n", strerror(errno));
    return;
  }

  pid_t pid = fork();
  if (pid < 0) {
    close(pipefd[0]);
    close(pipefd[1]);
    dprintf(client_fd, "EXIT 1\nfork failed: %s\n", strerror(errno));
    return;
  }

  if (pid == 0) {
    dup2(pipefd[1], STDOUT_FILENO);
    dup2(pipefd[1], STDERR_FILENO);
    close(pipefd[0]);
    close(pipefd[1]);
    execl(g_client_path, "fanctl", "--root", command, (char *)NULL);
    dprintf(STDOUT_FILENO, "exec failed: %s\n", strerror(errno));
    _exit(127);
  }

  close(pipefd[1]);
  int status = 1;
  char buffer[4096];
  ssize_t nread;
  waitpid(pid, &status, 0);
  int exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
  dprintf(client_fd, "EXIT %d\n", exit_code);

  while ((nread = read(pipefd[0], buffer, sizeof(buffer))) > 0) {
    write(client_fd, buffer, (size_t)nread);
  }

  close(pipefd[0]);
}

static bool init_paths(void) {
  const char *sudo_user = getenv("SUDO_USER");
  struct passwd *pw = NULL;

  if (sudo_user != NULL && sudo_user[0] != '\0') {
    pw = getpwnam(sudo_user);
  }
  if (pw == NULL) {
    pw = getpwuid(getuid());
  }
  if (pw == NULL || pw->pw_dir == NULL) {
    return false;
  }

  g_target_uid = pw->pw_uid;
  g_target_gid = pw->pw_gid;
  snprintf(g_socket_path, sizeof(g_socket_path), "%s/.fanctld.sock", pw->pw_dir);
  snprintf(g_client_path, sizeof(g_client_path), "%s/.local/bin/fanctl", pw->pw_dir);
  return true;
}

int main(void) {
  signal(SIGINT, on_signal);
  signal(SIGTERM, on_signal);
  signal(SIGPIPE, SIG_IGN);
  atexit(cleanup);

  if (!init_paths()) {
    fprintf(stderr, "failed to determine runtime paths\n");
    return 1;
  }

  g_server_fd = setup_server();
  if (g_server_fd < 0) {
    fprintf(stderr, "failed to create socket at %s: %s\n", g_socket_path, strerror(errno));
    return 1;
  }

  for (;;) {
    int client_fd = accept(g_server_fd, NULL, NULL);
    if (client_fd < 0) {
      if (errno == EINTR) {
        continue;
      }
      fprintf(stderr, "accept failed: %s\n", strerror(errno));
      return 1;
    }

    serve_client(client_fd);
    close(client_fd);
  }
}
