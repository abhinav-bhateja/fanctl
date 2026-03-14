#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <errno.h>
#include <mach/mach_error.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pwd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define KERNEL_INDEX_SMC 2

#define SMC_CMD_READ_BYTES 5
#define SMC_CMD_WRITE_BYTES 6
#define SMC_CMD_READ_KEYINFO 9

#define DATATYPE_FPE2 "fpe2"
#define DATATYPE_FLT "flt "
#define DATATYPE_SP78 "sp78"
#define DATATYPE_UINT8 "ui8 "
#define DATATYPE_UINT16 "ui16"
#define DATATYPE_UINT32 "ui32"

typedef char UInt32Char_t[5];
typedef char SMCBytes_t[32];

typedef struct {
  char major;
  char minor;
  char build;
  char reserved[1];
  uint16_t release;
} SMCKeyData_vers_t;

typedef struct {
  uint16_t version;
  uint16_t length;
  uint32_t cpuPLimit;
  uint32_t gpuPLimit;
  uint32_t memPLimit;
} SMCKeyData_pLimitData_t;

typedef struct {
  uint32_t dataSize;
  uint32_t dataType;
  char dataAttributes;
} SMCKeyData_keyInfo_t;

typedef struct {
  uint32_t key;
  SMCKeyData_vers_t vers;
  SMCKeyData_pLimitData_t pLimitData;
  SMCKeyData_keyInfo_t keyInfo;
  char result;
  char status;
  char data8;
  uint32_t data32;
  SMCBytes_t bytes;
} SMCKeyData_t;

typedef struct {
  UInt32Char_t key;
  uint32_t dataSize;
  UInt32Char_t dataType;
  SMCBytes_t bytes;
} SMCVal_t;

typedef struct {
  char key[5];
  bool exists;
  SMCVal_t value;
} ReadResult;

static io_connect_t g_conn = IO_OBJECT_NULL;
static bool g_use_color = false;
static char g_socket_path[sizeof(((struct sockaddr_un *)0)->sun_path)] = {0};

#define ANSI_RESET "\033[0m"
#define ANSI_BOLD "\033[1m"
#define ANSI_DIM "\033[2m"
#define ANSI_RED "\033[31m"
#define ANSI_GREEN "\033[32m"
#define ANSI_YELLOW "\033[33m"
#define ANSI_BLUE "\033[34m"
#define ANSI_CYAN "\033[36m"

static uint32_t fourcc_to_uint(const char *str, int size) {
  uint32_t total = 0;

  for (int i = 0; i < size; ++i) {
    total += (uint32_t)(unsigned char)str[i] << ((size - 1 - i) * 8);
  }

  return total;
}

static void uint_to_fourcc(char *str, uint32_t value) {
  snprintf(str, 5, "%c%c%c%c",
           (unsigned int)(value >> 24),
           (unsigned int)(value >> 16),
           (unsigned int)(value >> 8),
           (unsigned int)value);
}

static float decode_fpe2(const unsigned char *bytes, int size) {
  float total = 0.0f;

  for (int i = 0; i < size; ++i) {
    if (i == (size - 1)) {
      total += (bytes[i] & 0xff) >> 2;
    } else {
      total += bytes[i] << ((size - 1 - i) * 6);
    }
  }

  total += (bytes[size - 1] & 0x03) * 0.25f;
  return total;
}

static float decode_flt(const char *bytes, uint32_t size) {
  union {
    uint32_t raw;
    float value;
  } u = {0};

  if (size != 4) {
    return -1.0f;
  }

  u.raw = ((uint32_t)(unsigned char)bytes[3] << 24) |
          ((uint32_t)(unsigned char)bytes[2] << 16) |
          ((uint32_t)(unsigned char)bytes[1] << 8) |
          (uint32_t)(unsigned char)bytes[0];
  return u.value;
}

static void encode_fpe2(float value, char *out, uint32_t out_size) {
  uint16_t scaled = (uint16_t)(value * 4.0f);

  memset(out, 0, (size_t)out_size);
  if (out_size >= 2) {
    out[0] = (char)((scaled >> 8) & 0xff);
    out[1] = (char)(scaled & 0xff);
  } else if (out_size == 1) {
    out[0] = (char)(scaled & 0xff);
  }
}

static void encode_flt(float value, char *out, uint32_t out_size) {
  union {
    uint32_t raw;
    float value;
  } u = {0};

  memset(out, 0, (size_t)out_size);
  if (out_size != 4) {
    return;
  }

  u.value = value;
  out[0] = (char)(u.raw & 0xff);
  out[1] = (char)((u.raw >> 8) & 0xff);
  out[2] = (char)((u.raw >> 16) & 0xff);
  out[3] = (char)((u.raw >> 24) & 0xff);
}

static uint32_t decode_uint(const char *bytes, uint32_t size) {
  uint32_t value = 0;

  for (uint32_t i = 0; i < size; ++i) {
    value = (value << 8) | (unsigned char)bytes[i];
  }

  return value;
}

static void encode_uint(uint32_t value, char *out, uint32_t out_size) {
  memset(out, 0, (size_t)out_size);
  for (uint32_t i = 0; i < out_size; ++i) {
    uint32_t shift = (out_size - 1 - i) * 8;
    out[i] = (char)((value >> shift) & 0xff);
  }
}

static const char *kern_err(kern_return_t kr) {
  return mach_error_string(kr);
}

static const char *style(const char *code) {
  return g_use_color ? code : "";
}

static bool init_paths(void) {
  struct passwd *pw = getpwuid(getuid());
  if (pw == NULL || pw->pw_dir == NULL) {
    return false;
  }

  snprintf(g_socket_path, sizeof(g_socket_path), "%s/.fanctld.sock", pw->pw_dir);
  return true;
}

static int connect_helper(void) {
  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0) {
    return -1;
  }

  struct sockaddr_un addr = {0};
  addr.sun_family = AF_UNIX;
  snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", g_socket_path);

  if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
    close(fd);
    return -1;
  }

  return fd;
}

static int run_via_helper(const char *command) {
  int fd = connect_helper();
  if (fd < 0) {
    return -1;
  }

  dprintf(fd, "%s\n", command);

  char header[32] = {0};
  size_t used = 0;
  while (used + 1 < sizeof(header)) {
    ssize_t n = read(fd, header + used, 1);
    if (n <= 0) {
      close(fd);
      return -1;
    }
    if (header[used] == '\n') {
      header[used] = '\0';
      break;
    }
    used += (size_t)n;
  }

  int status = 1;
  if (sscanf(header, "EXIT %d", &status) != 1) {
    close(fd);
    return -1;
  }

  char buffer[4096];
  ssize_t nread;
  while ((nread = read(fd, buffer, sizeof(buffer))) > 0) {
    fwrite(buffer, 1, (size_t)nread, stdout);
  }

  close(fd);
  return status;
}

static kern_return_t smc_call(int index, SMCKeyData_t *input, SMCKeyData_t *output) {
  size_t in_size = sizeof(*input);
  size_t out_size = sizeof(*output);
  return IOConnectCallStructMethod(g_conn, (uint32_t)index, input, in_size, output, &out_size);
}

static kern_return_t smc_open(void) {
  mach_port_t main_port = MACH_PORT_NULL;
  io_service_t service;
  kern_return_t kr = IOMainPort(MACH_PORT_NULL, &main_port);
  if (kr != kIOReturnSuccess) {
    return kr;
  }

  service = IOServiceGetMatchingService(main_port, IOServiceMatching("AppleSMC"));
  if (service == IO_OBJECT_NULL) {
    return kIOReturnNotFound;
  }

  kr = IOServiceOpen(service, mach_task_self(), 0, &g_conn);
  IOObjectRelease(service);
  return kr;
}

static kern_return_t smc_close(void) {
  if (g_conn == IO_OBJECT_NULL) {
    return kIOReturnSuccess;
  }
  kern_return_t kr = IOServiceClose(g_conn);
  g_conn = IO_OBJECT_NULL;
  return kr;
}

static kern_return_t smc_read_key(const char *key, SMCVal_t *val) {
  SMCKeyData_t input = {0};
  SMCKeyData_t output = {0};

  memset(val, 0, sizeof(*val));
  input.key = fourcc_to_uint(key, 4);
  input.data8 = SMC_CMD_READ_KEYINFO;

  kern_return_t kr = smc_call(KERNEL_INDEX_SMC, &input, &output);
  if (kr != kIOReturnSuccess) {
    return kr;
  }

  val->dataSize = output.keyInfo.dataSize;
  uint_to_fourcc(val->dataType, output.keyInfo.dataType);
  memcpy(val->key, key, 4);
  val->key[4] = '\0';

  input.keyInfo.dataSize = val->dataSize;
  input.data8 = SMC_CMD_READ_BYTES;

  kr = smc_call(KERNEL_INDEX_SMC, &input, &output);
  if (kr != kIOReturnSuccess) {
    return kr;
  }

  memcpy(val->bytes, output.bytes, sizeof(output.bytes));
  return kIOReturnSuccess;
}

static kern_return_t smc_write_key(const char *key, const char *bytes, uint32_t data_size) {
  SMCVal_t existing = {0};
  kern_return_t kr = smc_read_key(key, &existing);
  if (kr != kIOReturnSuccess) {
    return kr;
  }

  SMCKeyData_t input = {0};
  SMCKeyData_t output = {0};

  input.key = fourcc_to_uint(key, 4);
  input.data8 = SMC_CMD_WRITE_BYTES;
  input.keyInfo.dataSize = data_size;
  memcpy(input.bytes, bytes, data_size);

  return smc_call(KERNEL_INDEX_SMC, &input, &output);
}

static ReadResult try_read_key(const char *key) {
  ReadResult result = {0};
  strncpy(result.key, key, sizeof(result.key) - 1);
  if (smc_read_key(key, &result.value) == kIOReturnSuccess) {
    result.exists = true;
  }
  return result;
}

static int read_fan_count(void) {
  SMCVal_t value = {0};
  if (smc_read_key("FNum", &value) != kIOReturnSuccess) {
    return -1;
  }
  return (int)decode_uint(value.bytes, value.dataSize);
}

static float read_rpm(const char *key) {
  SMCVal_t value = {0};
  if (smc_read_key(key, &value) != kIOReturnSuccess) {
    return -1.0f;
  }
  if (strcmp(value.dataType, DATATYPE_FPE2) == 0) {
    return decode_fpe2((const unsigned char *)value.bytes, (int)value.dataSize);
  }
  if (strcmp(value.dataType, DATATYPE_FLT) == 0) {
    return decode_flt(value.bytes, value.dataSize);
  }
  return -1.0f;
}

static bool write_numeric_key(const char *key, uint32_t integer_value, float float_value) {
  SMCVal_t current = {0};
  if (smc_read_key(key, &current) != kIOReturnSuccess) {
    return false;
  }

  char encoded[32] = {0};
  if (strcmp(current.dataType, DATATYPE_FPE2) == 0) {
    encode_fpe2(float_value, encoded, current.dataSize);
  } else if (strcmp(current.dataType, DATATYPE_FLT) == 0) {
    encode_flt(float_value, encoded, current.dataSize);
  } else if (strcmp(current.dataType, DATATYPE_UINT8) == 0 ||
             strcmp(current.dataType, DATATYPE_UINT16) == 0 ||
             strcmp(current.dataType, DATATYPE_UINT32) == 0) {
    encode_uint(integer_value, encoded, current.dataSize);
  } else {
    return false;
  }

  return smc_write_key(key, encoded, current.dataSize) == kIOReturnSuccess;
}

static bool set_manual_mode_for_fan(int fan, bool manual) {
  char key[5] = {0};
  snprintf(key, sizeof(key), "F%dMd", fan);
  if (write_numeric_key(key, manual ? 1U : 0U, manual ? 1.0f : 0.0f)) {
    return true;
  }

  ReadResult fs = try_read_key("FS! ");
  if (!fs.exists) {
    return false;
  }

  uint32_t mode_bits = decode_uint(fs.value.bytes, fs.value.dataSize);
  if (manual) {
    mode_bits |= (1U << fan);
  } else {
    mode_bits &= ~(1U << fan);
  }

  return write_numeric_key("FS! ", mode_bits, (float)mode_bits);
}

static bool set_target_rpm_for_fan(int fan, float rpm) {
  char key[5] = {0};
  snprintf(key, sizeof(key), "F%dTg", fan);
  return write_numeric_key(key, (uint32_t)rpm, rpm);
}

static bool read_manual_mode_for_fan(int fan, bool *manual) {
  char key[5] = {0};
  snprintf(key, sizeof(key), "F%dMd", fan);

  ReadResult direct = try_read_key(key);
  if (direct.exists) {
    *manual = decode_uint(direct.value.bytes, direct.value.dataSize) != 0;
    return true;
  }

  ReadResult fs = try_read_key("FS! ");
  if (!fs.exists) {
    return false;
  }

  *manual = (decode_uint(fs.value.bytes, fs.value.dataSize) & (1U << fan)) != 0;
  return true;
}

static bool read_float_key(const char *key, float *value) {
  *value = read_rpm(key);
  return *value >= 0.0f;
}

static void print_rpm_line(const char *label, float rpm) {
  printf("  %-7s %8.0f RPM\n", label, rpm);
}

static void print_raw_key_if_exists(const char *label, const char *key) {
  ReadResult result = try_read_key(key);
  if (!result.exists) {
    return;
  }

  printf("  %-7s ", label);
  if (strcmp(result.value.dataType, DATATYPE_FPE2) == 0) {
    printf("%.2f\n", decode_fpe2((const unsigned char *)result.value.bytes, (int)result.value.dataSize));
    return;
  }

  if (strcmp(result.value.dataType, DATATYPE_FLT) == 0) {
    printf("%.2f\n", decode_flt(result.value.bytes, result.value.dataSize));
    return;
  }

  if (strcmp(result.value.dataType, DATATYPE_SP78) == 0 && result.value.dataSize >= 2) {
    int int_value = (((unsigned char)result.value.bytes[0] * 256) + (unsigned char)result.value.bytes[1]) >> 2;
    printf("%.2f\n", int_value / 64.0);
    return;
  }

  printf("0x");
  for (uint32_t i = 0; i < result.value.dataSize; ++i) {
    printf("%02x", (unsigned char)result.value.bytes[i]);
  }
  printf(" (%s%s%s, %u bytes)\n",
         result.value.dataType,
         result.value.dataType[3] == '\0' ? "" : "",
         "",
         result.value.dataSize);
}

static int cmd_status(void) {
  int fans = read_fan_count();
  if (fans < 0) {
    fprintf(stderr, "failed to read FNum\n");
    return 1;
  }

  printf("%s%sfanctl%s  %sstatus%s\n",
         style(ANSI_BOLD),
         style(ANSI_CYAN),
         style(ANSI_RESET),
         style(ANSI_DIM),
         style(ANSI_RESET));
  printf("%sDetected%s %d fan%s\n",
         style(ANSI_BOLD),
         style(ANSI_RESET),
         fans,
         fans == 1 ? "" : "s");

  for (int fan = 0; fan < fans; ++fan) {
    char key[5] = {0};
    float actual = -1.0f;
    float min = -1.0f;
    float max = -1.0f;
    float target = -1.0f;
    bool manual = false;
    bool has_mode = read_manual_mode_for_fan(fan, &manual);

    printf("\n%sFan %d%s  %s[%s]%s\n",
           style(ANSI_BOLD),
           fan,
           style(ANSI_RESET),
           manual ? style(ANSI_YELLOW) : style(ANSI_GREEN),
           has_mode ? (manual ? "manual" : "auto") : "unknown",
           style(ANSI_RESET));

    snprintf(key, sizeof(key), "F%dAc", fan);
    if (read_float_key(key, &actual)) {
      print_rpm_line("actual", actual);
    } else {
      print_raw_key_if_exists("actual", key);
    }

    snprintf(key, sizeof(key), "F%dMn", fan);
    if (read_float_key(key, &min)) {
      print_rpm_line("min", min);
    } else {
      print_raw_key_if_exists("min", key);
    }

    snprintf(key, sizeof(key), "F%dMx", fan);
    if (read_float_key(key, &max)) {
      print_rpm_line("max", max);
    } else {
      print_raw_key_if_exists("max", key);
    }

    snprintf(key, sizeof(key), "F%dTg", fan);
    if (read_float_key(key, &target)) {
      print_rpm_line("target", target);
    } else {
      print_raw_key_if_exists("target", key);
    }
  }

  return 0;
}

static int cmd_max(void) {
  int fans = read_fan_count();
  if (fans < 0) {
    fprintf(stderr, "failed to read FNum\n");
    return 1;
  }

  bool ok = true;
  for (int fan = 0; fan < fans; ++fan) {
    char max_key[5] = {0};
    snprintf(max_key, sizeof(max_key), "F%dMx", fan);
    float max_rpm = read_rpm(max_key);
    if (max_rpm <= 0.0f) {
      fprintf(stderr, "%s!%s fan %d: failed to read max rpm\n",
              style(ANSI_RED), style(ANSI_RESET), fan);
      ok = false;
      continue;
    }

    if (!set_manual_mode_for_fan(fan, true)) {
      fprintf(stderr, "%s!%s fan %d: failed to switch to manual mode\n",
              style(ANSI_RED), style(ANSI_RESET), fan);
      ok = false;
      continue;
    }

    if (!set_target_rpm_for_fan(fan, max_rpm)) {
      fprintf(stderr, "%s!%s fan %d: failed to write target rpm %.0f\n",
              style(ANSI_RED), style(ANSI_RESET), fan, max_rpm);
      ok = false;
      continue;
    }

    printf("%s+%s fan %d -> %smanual%s at %.0f RPM\n",
           style(ANSI_GREEN), style(ANSI_RESET), fan,
           style(ANSI_YELLOW), style(ANSI_RESET), max_rpm);
  }

  return ok ? 0 : 1;
}

static int cmd_auto(void) {
  int fans = read_fan_count();
  if (fans < 0) {
    fprintf(stderr, "failed to read FNum\n");
    return 1;
  }

  bool ok = true;
  for (int fan = 0; fan < fans; ++fan) {
    if (!set_manual_mode_for_fan(fan, false)) {
      fprintf(stderr, "%s!%s fan %d: failed to restore automatic mode\n",
              style(ANSI_RED), style(ANSI_RESET), fan);
      ok = false;
      continue;
    }
    printf("%s+%s fan %d -> %sauto%s\n",
           style(ANSI_GREEN), style(ANSI_RESET), fan,
           style(ANSI_GREEN), style(ANSI_RESET));
  }

  return ok ? 0 : 1;
}

static void usage(const char *argv0) {
  fprintf(stderr, "usage: sudo %s <status|max|auto|turbo|normal>\n", argv0);
  fprintf(stderr, "aliases: sudo fanstatus | sudo fanmax | sudo fanauto\n");
}

static const char *base_name(const char *path) {
  const char *slash = strrchr(path, '/');
  return slash ? slash + 1 : path;
}

static const char *command_from_argv(int argc, char **argv) {
  const char *prog = base_name(argv[0]);

  if (argc == 3 && strcmp(argv[1], "--root") == 0) {
    return argv[2];
  }

  if (strcmp(prog, "fanmax") == 0) {
    return "max";
  }
  if (strcmp(prog, "fanauto") == 0) {
    return "auto";
  }
  if (strcmp(prog, "fanstatus") == 0) {
    return "status";
  }

  if (argc == 2) {
    if (strcmp(argv[1], "turbo") == 0) {
      return "max";
    }
    if (strcmp(argv[1], "normal") == 0) {
      return "auto";
    }
    return argv[1];
  }

  return NULL;
}

int main(int argc, char **argv) {
  const char *command = command_from_argv(argc, argv);
  if (command == NULL) {
    usage(argv[0]);
    return 2;
  }

  g_use_color = isatty(STDOUT_FILENO);
  if (!init_paths()) {
    fprintf(stderr, "failed to determine runtime paths\n");
    return 1;
  }

  if (geteuid() != 0) {
    int helper_rc = run_via_helper(command);
    if (helper_rc >= 0) {
      return helper_rc;
    }

    fprintf(stderr, "fanctl helper not available; run with sudo or install the helper\n");
    return 1;
  }

  kern_return_t kr = smc_open();
  if (kr != kIOReturnSuccess) {
    fprintf(stderr, "failed to open AppleSMC: %s (%d)\n", kern_err(kr), kr);
    return 1;
  }

  int rc = 0;
  if (strcmp(command, "status") == 0) {
    rc = cmd_status();
  } else if (strcmp(command, "max") == 0) {
    rc = cmd_max();
  } else if (strcmp(command, "auto") == 0) {
    rc = cmd_auto();
  } else {
    usage(argv[0]);
    rc = 2;
  }

  kern_return_t close_kr = smc_close();
  if (close_kr != kIOReturnSuccess) {
    fprintf(stderr, "failed to close AppleSMC: %s (%d)\n", kern_err(close_kr), close_kr);
    return 1;
  }

  return rc;
}
