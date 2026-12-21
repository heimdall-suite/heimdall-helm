#include "board_features.h"

#if HELM_FEATURE_CLI

#include "cli.h"

#include "FreeRTOS.h"
#include "task.h"
#include "task_priorities.h"
#include "board.h"
#include "diag.h"
#include "shell.h"
#include "usb_cdc.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if HELM_HAS_ROM_BOOTLOADER_JUMP
#include "bootloader.h"
#endif
#if HELM_FEATURE_PARAMS_PERSIST
#include "cfg_live.h"
#include "output.h"
#include "params.h"
#if HELM_HAS_IMU
#include "imu.h"
#endif
#endif
#if HELM_HAS_GPS_UART_TRANSPORT
#include "gps.h"
#endif
#if HELM_HAS_EXT_I2C && HELM_FEATURE_PARAMS_PERSIST
#include "mag.h"
#endif
#if HELM_HAS_SPI_NAND
#include "log_storage.h"
#endif
#if HELM_FEATURE_BLACKBOX && HELM_HAS_SPI_NAND
#include "blackbox.h"
#endif

#include "board_hal.h"

/* `status`: board name, uptime and why it last restarted (#101). */
static void cmd_status(const char *args) {
    (void)args;
    char line[112];
    snprintf(line, sizeof(line), "board: %s  uptime: %lu ms  reset: %s (0x%08lx)\r\n", HELM_BOARD_NAME,
             (unsigned long)HAL_GetTick(), board_reset_cause(), (unsigned long)board_reset_flags());
    shell_print(line);
}

#if HELM_HAS_ROM_BOOTLOADER_JUMP
/* `dfu`: reboots into the chip's ROM bootloader over the CLI's own
   cable, so no BOOT button or ST-Link is needed to flash. USB DFU on
   matek_h743; on afroflight32 (#28) the UART bootloader (AN3155) on the
   same USART1. Only on boards with HELM_HAS_ROM_BOOTLOADER_JUMP (#13). */
static void cmd_dfu(const char *args) {
    (void)args;
    shell_print("rebooting into ROM bootloader...\r\n");
    bootloader_request_dfu();
}
#endif

#if HELM_FEATURE_PARAMS_PERSIST
/* `param`: list, show and set (#32). The four .port settings show and
   take letters; every other value is a number, signed for I32. */
static char const *param_format(ParamId id, uint32_t value, char *buf, size_t len) {
    if (g_paramDefs[id].type == PARAM_TYPE_I32) {
        snprintf(buf, len, "%ld", (long)(int32_t)value);
    } else {
        snprintf(buf, len, "%lu", (unsigned long)value);
    }
    return buf;
}

static void param_print_value(ParamId id) {
    uint32_t value = 0;
    param_get_u32(id, &value); /* callers check the id */
    char line[80];

    /* .port shows a letter, or "none". */
    if (param_id_is_port_field(id)) {
        if (value == PARAM_PORT_UNSET) {
            snprintf(line, sizeof(line), "%s = none\r\n", g_paramDefs[id].name);
        } else {
            snprintf(line, sizeof(line), "%s = %c\r\n", g_paramDefs[id].name, (char)('a' + value));
        }
        shell_print(line);
        return;
    }

    char num[16];
    snprintf(line, sizeof(line), "%s = %s\r\n", g_paramDefs[id].name, param_format(id, value, num, sizeof(num)));
    shell_print(line);
}

/* A .port value: one letter (any case) or "none". False for anything
   else. */
static bool param_parse_port_value(char const *str, uint32_t *outValue) {
    if (strcmp(str, "none") == 0) {
        *outValue = PARAM_PORT_UNSET;
        return true;
    }
    if (strlen(str) == 1 && isalpha((unsigned char)str[0])) {
        *outValue = (uint32_t)(tolower((unsigned char)str[0]) - 'a');
        return true;
    }
    return false;
}

/* The one write path for `param set` and `cfg set` (#69): parse, then
   the store's checked setter. Both get the same result for the same
   input; only the printing differs. */
static ParamResult param_apply(ParamId id, char const *valueStr) {
    if (param_id_is_port_field(id)) {
        uint32_t portValue = 0;
        if (!param_parse_port_value(valueStr, &portValue)) {
            return PARAM_ERR_FORMAT;
        }
        /* param_set_port() owns the existence + collision checks (#54). */
        return param_set_port(id, (uint8_t)portValue, param_port_transport(id));
    }

    /* Strict parse -- strtoul alone silently turned "abc" into 0. */
    char *end = NULL;
    bool const isSigned = g_paramDefs[id].type == PARAM_TYPE_I32;
    uint32_t const value =
        isSigned ? (uint32_t)strtol(valueStr, &end, 0) : (uint32_t)strtoul(valueStr, &end, 0);
    if (end == valueStr || *end != '\0' || (!isSigned && valueStr[0] == '-')) {
        return PARAM_ERR_FORMAT;
    }
    return param_set_checked(id, value);
}

static char const *const kUnitNames[] = {"", "us", "mdps", "cdeg", "ms", "Hz", "mg", "dps", "nT", "permille"}; /* ParamUnit */

/* Why a value was rejected, from the setting's metadata. `cfg` sends
   the same as fields (min, max). */
static void param_print_reject_detail(ParamId id, ParamResult result) {
    ParamDef const *def = &g_paramDefs[id];
    char detail[48];
    if (result == PARAM_ERR_RANGE) {
        char lo[16];
        char hi[16];
        snprintf(detail, sizeof(detail), " (%s..%s%s)", param_format(id, def->min, lo, sizeof(lo)),
                 param_format(id, def->max, hi, sizeof(hi)), kUnitNames[def->unit]);
        shell_print(detail);
    } else if (result == PARAM_ERR_CHOICE) {
        shell_print(" (");
        shell_print(def->choices);
        shell_print(")");
    } else if (result == PARAM_ERR_FORMAT && def->kind == PARAM_KIND_PORT) {
        shell_print(" (expected a port letter or \"none\")");
    }
}

static void cmd_param(const char *args) {
    if (strcmp(args, "list") == 0) {
        for (uint16_t i = 0; i < PARAM_COUNT; i++) {
            param_print_value((ParamId)i);
        }
        if (param_unsaved()) {
            shell_print("(unsaved changes: param save keeps them, param revert drops them)\r\n");
        }
        return;
    }

    /* The shell's line buffer is const: tokenize a copy. */
    char buf[SHELL_MAX_LINE_LEN];
    strncpy(buf, args, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    char *verb = strtok(buf, " ");
    char *name = strtok(NULL, " ");
    char *valueStr = strtok(NULL, " ");

    if (verb != NULL && strcmp(verb, "show") == 0 && name != NULL) {
        int16_t const id = param_find_by_name(name);
        if (id < 0) {
            shell_print("no such param\r\n");
            return;
        }
        param_print_value((ParamId)id);
        return;
    }

    if (verb != NULL && strcmp(verb, "set") == 0 && name != NULL && valueStr != NULL) {
        int16_t const id = param_find_by_name(name);
        if (id < 0) {
            shell_print("no such param\r\n");
            return;
        }

        ParamResult const result = param_apply((ParamId)id, valueStr);
        if (result != PARAM_OK) {
            shell_print(param_result_status(result) == PARAM_STATUS_FAILED ? "FAILED -- " : "REJECTED -- ");
            shell_print(param_result_text(result));
            param_print_reject_detail((ParamId)id, result);
            shell_print("\r\n");
            return;
        }
        param_print_value((ParamId)id);
        shell_print((g_paramDefs[id].flags & PARAM_FLAG_REBOOT) ? "(not saved yet: param save, then reboot)\r\n"
                                                                : "(live now, not saved yet: param save)\r\n");
        return;
    }

    /* Set then save (#149): every pending change, whoever made it. */
    if (verb != NULL && strcmp(verb, "save") == 0 && name == NULL) {
        ParamResult const result = param_save();
        shell_print(result == PARAM_OK ? "saved" : "FAILED -- ");
        if (result != PARAM_OK) {
            shell_print(param_result_text(result));
        }
        shell_print("\r\n");
        return;
    }
    if (verb != NULL && strcmp(verb, "revert") == 0 && name == NULL) {
        ParamResult const result = param_revert();
        shell_print(result == PARAM_OK ? "reverted to the saved values" : "FAILED -- ");
        if (result != PARAM_OK) {
            shell_print(param_result_text(result));
        }
        shell_print("\r\n");
        return;
    }
    if (verb != NULL && strcmp(verb, "status") == 0 && name == NULL) {
        shell_print(param_unsaved() ? "unsaved changes: param save keeps them, param revert drops them\r\n"
                                    : "no unsaved changes\r\n");
        return;
    }

    shell_print("usage: param list | show <name> | set <name> <value> | save | revert | status\r\n");
}

/* ---- `cfg`: the interface for clients (#69) ----
   One JSON object per line, each with a "t" (type). Documented in
   .docs/cli.md; bump CFG_PROTO_VERSION on any change a client must know
   about. Clients skip lines not starting with '{' (the shell echoes
   input). Every string printed is a fixed name without characters JSON
   would escape.
   2 (#149): `cfg set` no longer saves; `cfg save`/`cfg revert`, and
   "unsaved" in info, set, save, revert and calibrate. */
#define CFG_PROTO_VERSION 2

static void json_kv_str(char const *key, char const *value) {
    shell_print(",\"");
    shell_print(key);
    shell_print("\":\"");
    shell_print(value);
    shell_print("\"");
}

static void json_kv_raw(char const *key, char const *num) {
    shell_print(",\"");
    shell_print(key);
    shell_print("\":");
    shell_print(num);
}

/* "unsaved": param_unsaved() (#149). */
static void json_kv_unsaved(void) {
    json_kv_raw("unsaved", param_unsaved() ? "true" : "false");
}

static void json_kv_u32(char const *key, uint32_t value) {
    char num[16];
    snprintf(num, sizeof(num), "%lu", (unsigned long)value);
    json_kv_raw(key, num);
}

/* A value as JSON: the port letter or "none" as a string, everything
   else a number. */
static void json_kv_param_value(char const *key, ParamId id, uint32_t value) {
    if (g_paramDefs[id].kind == PARAM_KIND_PORT) {
        char letter[2] = {0, 0};
        if (value != PARAM_PORT_UNSET) {
            letter[0] = (char)('a' + value);
        }
        json_kv_str(key, value == PARAM_PORT_UNSET ? "none" : letter);
        return;
    }
    char num[16];
    json_kv_raw(key, param_format(id, value, num, sizeof(num)));
}

/* "0=SBUS,1=CRSF" -> ,"choices":[[0,"SBUS"],[1,"CRSF"]] */
static void json_kv_choices(char const *choices) {
    shell_print(",\"choices\":[");
    char const *p = choices;
    bool first = true;
    while (*p != '\0') {
        char const *eq = strchr(p, '=');
        if (eq == NULL) {
            break;
        }
        char const *comma = strchr(eq, ',');
        size_t const labelLen = comma != NULL ? (size_t)(comma - eq - 1) : strlen(eq + 1);
        char item[40];
        snprintf(item, sizeof(item), "%s[%.*s,\"%.*s\"]", first ? "" : ",", (int)(eq - p), p, (int)labelLen,
                 eq + 1);
        shell_print(item);
        first = false;
        if (comma == NULL) {
            break;
        }
        p = comma + 1;
    }
    shell_print("]");
}

static char const *const kKindNames[] = {"number", "bool", "enum", "port"};

static void cfg_print_param(ParamId id) {
    ParamDef const *def = &g_paramDefs[id];
    uint32_t value = 0;
    param_get_u32(id, &value);

    shell_print("{\"t\":\"param\"");
    json_kv_str("name", def->name);
    json_kv_str("kind", kKindNames[def->kind]);
    json_kv_param_value("value", id, value);
    json_kv_param_value("default", id, def->defaultValue);
    if (def->kind == PARAM_KIND_NUMBER) {
        json_kv_param_value("min", id, def->min);
        json_kv_param_value("max", id, def->max);
    } else if (def->kind == PARAM_KIND_ENUM) {
        json_kv_choices(def->choices);
    } else if (def->kind == PARAM_KIND_PORT) {
        json_kv_str("transport", param_port_transport(id) == PARAM_PORT_TRANSPORT_I2C ? "i2c" : "uart");
    }
    if (def->unit != PARAM_UNIT_NONE) {
        json_kv_str("unit", kUnitNames[def->unit]);
    }
    json_kv_str("apply", (def->flags & PARAM_FLAG_REBOOT) ? "reboot" : "live");
    if (def->flags & PARAM_FLAG_HIDDEN) {
        shell_print(",\"hidden\":true");
    }
    shell_print("}\r\n");
}

static void cfg_print_ports(char const *key, ParamPortTransport transport) {
    char letters[HELM_PORT_LETTER_COUNT + 1];
    size_t n = 0;
    for (uint8_t i = 0; i < HELM_PORT_LETTER_COUNT; i++) {
        if (param_port_exists(i, transport)) {
            letters[n++] = (char)('a' + i);
        }
    }
    letters[n] = '\0';
    json_kv_str(key, letters);
}

static void cfg_info(void) {
    shell_print("{\"t\":\"info\"");
    json_kv_u32("proto", CFG_PROTO_VERSION);
    json_kv_str("board", HELM_BOARD_NAME);
    json_kv_str("fw", HELM_FW_REV);
    json_kv_str("reset", board_reset_cause());
    json_kv_u32("servos", HELM_SERVO_COUNT);
    cfg_print_ports("uart", PARAM_PORT_TRANSPORT_UART);
    cfg_print_ports("i2c", PARAM_PORT_TRANSPORT_I2C);
    shell_print(",\"slots\":[");
    for (uint8_t i = 0; i < HELM_SERVO_COUNT; i++) {
        OutputSlotInfo info;
        if (!output_slot_info(i, &info)) {
            break;
        }
        char item[48];
        if (info.isPassthrough) {
            snprintf(item, sizeof(item), "%s{\"i\":%u,\"label\":\"%s\",\"src\":\"ch%u\"}", i == 0 ? "" : ",",
                     (unsigned)i, info.label, (unsigned)(info.channelIndex + 1U));
        } else {
            snprintf(item, sizeof(item), "%s{\"i\":%u,\"label\":\"%s\",\"src\":\"%s\"}", i == 0 ? "" : ",",
                     (unsigned)i, info.label, info.function);
        }
        shell_print(item);
    }
    shell_print("]");
    cfg_live_print_info(); /* #71 */
#if HELM_HAS_IMU
    /* What `cfg <target> <action>` this board can do: a client shows a
       button only for these. */
    shell_print(",\"actions\":[\"imu.calibrate\"]");
#endif
    json_kv_unsaved();
    shell_print("}\r\n");
}

/* status, plus code when not ok (#69). No English: the client
   translates the code. */
static void json_kv_result(ParamResult result) {
    json_kv_str("status", param_status_name(param_result_status(result)));
    if (result != PARAM_OK) {
        json_kv_str("code", param_result_code(result));
    }
}

/* An unknown `cfg` command: not a setting's result, so its own code, in
   the not_found class. */
static void cfg_unknown_command(void) {
    shell_print("{\"t\":\"error\"");
    json_kv_str("status", param_status_name(PARAM_STATUS_NOT_FOUND));
    json_kv_str("code", "unknown_command");
    shell_print("}\r\n");
}

#if HELM_HAS_IMU
/* `imu calibrate`'s result as a code (no English: the client translates). */
static char const *imu_calibrate_code(ImuCalibrateResult result) {
    switch (result) {
    case IMU_CALIBRATE_OK:
        return "ok";
    case IMU_CALIBRATE_MOVING:
        return "moving";
    case IMU_CALIBRATE_TILTED:
        return "tilted";
    case IMU_CALIBRATE_NO_DATA:
        return "no_data";
    case IMU_CALIBRATE_BAD_READING:
        return "bad_reading";
    case IMU_CALIBRATE_NOT_SAVED:
        return "not_saved";
    case IMU_CALIBRATE_NO_FIRST_STEP:
        return "no_first_step";
    case IMU_CALIBRATE_NOT_TURNED:
        return "not_turned";
    }
    return "no_data";
}

/* `cfg imu calibrate`: `imu calibrate` for a client. Blocks ~2 s like it,
   so the stream pauses meanwhile; the keepalive restarts afterwards, or a
   client's session would lapse during its own command. The new imu.*
   values are in `cfg params`. */
static void cfg_imu_calibrate(void) {
    ImuCalibrateResult const result = imu_calibrate();
    cfg_live_touch();
    shell_print("{\"t\":\"calibrate\"");
    json_kv_str("target", "imu");
    /* Moving or tilted: the boat's fault, try again; the rest: the board's. */
    bool const refused = result == IMU_CALIBRATE_MOVING || result == IMU_CALIBRATE_TILTED;
    json_kv_str("status", result == IMU_CALIBRATE_OK ? "ok" : refused ? "rejected" : "failed");
    if (result != IMU_CALIBRATE_OK) {
        json_kv_str("code", imu_calibrate_code(result));
    }
    json_kv_unsaved(); /* the new imu.* values are set, not saved (#149) */
    shell_print("}\r\n");
}
#endif

/* `cfg save` / `cfg revert` (#149): {"t":"save"|"revert", status, code
   when not ok, unsaved}. A save blocks about a second on matek_h743, so
   the keepalive restarts afterwards, as for calibrate. */
static void cfg_save_or_revert(char const *type, ParamResult result) {
    cfg_live_touch();
    shell_print("{\"t\":\"");
    shell_print(type);
    shell_print("\"");
    json_kv_result(result);
    json_kv_unsaved();
    shell_print("}\r\n");
}

static void cmd_cfg(const char *args) {
    cfg_live_touch(); /* any cfg command keeps a client's stream alive (#71) */
    if (cfg_live_command(args)) {
        return;
    }
#if HELM_HAS_IMU
    if (strcmp(args, "imu calibrate") == 0) {
        cfg_imu_calibrate();
        return;
    }
#endif
    if (strcmp(args, "info") == 0) {
        cfg_info();
        return;
    }
    if (strcmp(args, "save") == 0) {
        cfg_save_or_revert("save", param_save());
        return;
    }
    if (strcmp(args, "revert") == 0) {
        cfg_save_or_revert("revert", param_revert());
        return;
    }
    if (strcmp(args, "params") == 0) {
        for (uint16_t i = 0; i < PARAM_COUNT; i++) {
            cfg_print_param((ParamId)i);
        }
        shell_print("{\"t\":\"end\"");
        json_kv_u32("n", PARAM_COUNT);
        shell_print("}\r\n");
        return;
    }

    char buf[SHELL_MAX_LINE_LEN];
    strncpy(buf, args, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    char *verb = strtok(buf, " ");
    char *name = strtok(NULL, " ");
    char *valueStr = strtok(NULL, " ");

    if (verb != NULL && strcmp(verb, "set") == 0 && name != NULL && valueStr != NULL) {
        int16_t const id = param_find_by_name(name);
        shell_print("{\"t\":\"set\"");
        json_kv_str("name", name);
        if (id < 0) {
            json_kv_result(PARAM_ERR_UNKNOWN_PARAM);
            shell_print("}\r\n");
            return;
        }
        ParamResult const result = param_apply((ParamId)id, valueStr);
        json_kv_result(result);
        if (result == PARAM_ERR_RANGE) {
            /* The limits it broke, so the client needn't look them up. A CHOICE
               error needs nothing: `cfg params` has the choices. */
            json_kv_param_value("min", (ParamId)id, g_paramDefs[id].min);
            json_kv_param_value("max", (ParamId)id, g_paramDefs[id].max);
        }
        uint32_t value = 0;
        param_get_u32((ParamId)id, &value);
        /* The value now set: the old one after a failure. */
        json_kv_param_value("value", (ParamId)id, value);
        json_kv_unsaved();
        shell_print("}\r\n");
        return;
    }

    cfg_unknown_command();
}
#endif

/* `reboot` (#69). Refused while there are unsaved changes (#149): a
   reboot would drop them, and the reboot-only setting just set is
   likely one of them. Save or revert first. */
static void cmd_reboot(const char *args) {
    (void)args;
#if HELM_FEATURE_PARAMS_PERSIST
    if (param_unsaved()) {
        shell_print("unsaved changes: param save keeps them, param revert drops them; then reboot\r\n");
        return;
    }
#endif
    shell_print("rebooting...\r\n");
    vTaskDelay(pdMS_TO_TICKS(100));
    NVIC_SystemReset();
}

#if HELM_FEATURE_PARAMS_PERSIST && HELM_HAS_IMU
/* `imu accel 1` / `imu accel 2` (#173): the accelerometer's offset, on
   the bench. Each step blocks ~2 s. */
static void cmd_imu_accel(char const *step) {
    static ImuAccelReport report;
    uint8_t const n = strcmp(step, "1") == 0 ? 1U : strcmp(step, "2") == 0 ? 2U : 0U;
    if (n == 0U) {
        shell_print("usage: imu accel 1 (flat, still), turn it 180 degrees on the same spot, imu accel 2\r\n");
        return;
    }
    shell_print("measuring, keep still...\r\n");
    ImuCalibrateResult const r = imu_accel_step(n, &report);
    char line[112];
    if (r != IMU_CALIBRATE_OK) {
        snprintf(line, sizeof(line), "imu accel %u: %s\r\n", (unsigned)n, imu_calibrate_result_name(r));
    } else if (n == 1U) {
        snprintf(line, sizeof(line), "imu accel 1: ok. Turn it 180 degrees on the same spot, then imu accel 2\r\n");
    } else {
        snprintf(line, sizeof(line), "imu accel 2: ok, turned %ld deg, offset x=%ld y=%ld mg\r\n",
                 (long)report.turnedDeg, (long)report.offsetMg[0], (long)report.offsetMg[1]);
        shell_print(line);
        snprintf(line, sizeof(line), "now imu calibrate (the level), then param save\r\n");
    }
    shell_print(line);
}

/* `imu calibrate` (#75): boat still and level. Blocks ~2 s. */
static void cmd_imu(const char *args) {
    if (strncmp(args, "accel", 5) == 0 && (args[5] == ' ' || args[5] == '\0')) {
        cmd_imu_accel(args[5] == ' ' ? &args[6] : "");
        return;
    }
    if (strcmp(args, "calibrate") != 0) {
        shell_print("usage: imu calibrate (boat still and level) | imu accel 1|2 (bench: accel offset)\r\n");
        return;
    }
    shell_print("calibrating, keep still...\r\n");
    shell_print("imu calibrate: ");
    shell_print(imu_calibrate_result_name(imu_calibrate()));
    shell_print("\r\n");
}
#endif

#if HELM_HAS_GPS_UART_TRANSPORT
/* `gps setup`: configures a u-blox M9/M10 for Helm and saves it in the
   module (gps.h). Blocks up to a few seconds. */
static void cmd_gps(const char *args) {
    if (strcmp(args, "setup") != 0) {
        shell_print("usage: gps setup (u-blox M9/M10: GGA+RMC at 10 Hz, the rest off, sea model, saved)\r\n");
        return;
    }
    gps_setup(shell_print);
}
#endif

#if HELM_HAS_EXT_I2C && HELM_FEATURE_PARAMS_PERSIST
static char const *mag_calibrate_result_name(MagCalResult r) {
    switch (r) {
    case MAG_CAL_OK:
        return "OK";
    case MAG_CAL_TOO_FEW:
        return "too few samples (turn for longer)";
    case MAG_CAL_NOT_TURNED:
        return "not turned through every direction (roll and pitch it too, not only around)";
    case MAG_CAL_FIELD_RANGE:
        return "not the Earth's field (a magnet or motor near?)";
    case MAG_CAL_POOR_FIT:
        return "the field bent as it moved (steel or a cable near?): not a clean sphere";
    case MAG_CAL_BUSY:
        return "a param save was running, nothing set: try again";
    }
    return "?";
}

/* v with one decimal, without float printf: "-2.4". */
static void fmt_tenths(char out[12], float v) {
    long const t = lroundf(v * 10.0f);
    long const a = t < 0 ? -t : t;
    snprintf(out, 12, "%s%ld.%ld", t < 0 ? "-" : "", a / 10, a % 10);
}

/* `mag calibrate start|status|stop|cancel` (#177): the compass task
   collects between start and stop, so nothing blocks here. */
static void cmd_mag(const char *args) {
    static char line[160];
    if (strcmp(args, "calibrate start") == 0) {
        mag_calibrate_start();
        shell_print("mag calibrate: collecting -- turn the module through every direction, then "
                    "mag calibrate stop\r\n");
        return;
    }
    if (strcmp(args, "calibrate status") == 0) {
        MagCalProgress p;
        mag_calibrate_progress(&p);
        if (!p.started) {
            shell_print("mag calibrate: not collecting\r\n");
            return;
        }
        snprintf(line, sizeof(line), "mag calibrate: %s samples=%lu rejected=%lu coverage=%u%% cells=0x%06lX\r\n",
                 p.running ? "collecting" : "time limit reached", (unsigned long)p.samples, (unsigned long)p.rejected,
                 (unsigned)p.status.coverage_pct, (unsigned long)p.status.cells);
        shell_print(line);
        if (p.status.fitted) {
            /* Tenths, without float printf. */
            long const radius = lroundf(p.status.radius_ut * 10.0f);
            long const residual = lroundf(p.status.residual_pct * 10.0f);
            snprintf(line, sizeof(line), "fit: radius_ut=%ld.%ld residual=%ld.%ld%% span_ut=[%ld %ld %ld]\r\n",
                     radius / 10, radius % 10, residual / 10, residual % 10, (long)p.span_ut[0], (long)p.span_ut[1],
                     (long)p.span_ut[2]);
        } else {
            snprintf(line, sizeof(line), "fit: none yet span_ut=[%ld %ld %ld]\r\n", (long)p.span_ut[0],
                     (long)p.span_ut[1], (long)p.span_ut[2]);
        }
        shell_print(line);
        return;
    }
    if (strcmp(args, "calibrate stop") == 0) {
        float offset[3];
        float soft[3][3];
        MagCalResult const r = mag_calibrate_finish(offset, soft);
        shell_print("mag calibrate: ");
        shell_print(mag_calibrate_result_name(r));
        shell_print("\r\n");
        if (r == MAG_CAL_OK) {
            snprintf(line, sizeof(line), "offset_nt=[%ld %ld %ld]\r\n", (long)lroundf(offset[0] * 1000.0f),
                     (long)lroundf(offset[1] * 1000.0f), (long)lroundf(offset[2] * 1000.0f));
            shell_print(line);
            snprintf(line, sizeof(line), "soft_permille: scale=[%ld %ld %ld] xy=%ld xz=%ld yz=%ld\r\n",
                     (long)lroundf(soft[0][0] * 1000.0f), (long)lroundf(soft[1][1] * 1000.0f),
                     (long)lroundf(soft[2][2] * 1000.0f), (long)lroundf(soft[0][1] * 1000.0f),
                     (long)lroundf(soft[0][2] * 1000.0f), (long)lroundf(soft[1][2] * 1000.0f));
            shell_print(line);
            shell_print("in use now; param save keeps it\r\n");
        }
        return;
    }
    if (strcmp(args, "calibrate cancel") == 0) {
        mag_calibrate_cancel();
        shell_print("mag calibrate: cancelled, nothing changed\r\n");
        return;
    }
    if (strcmp(args, "level start") == 0) {
        shell_print(mag_level_turn_start() ? "mag level: collecting -- turn it once around, level, at one spot, then "
                                             "mag level stop\r\n"
                                           : "mag level: calibrate first (mag calibrate)\r\n");
        return;
    }
    if (strcmp(args, "level status") == 0) {
        MagLevelProgress p;
        mag_level_turn_progress(&p);
        if (!p.started) {
            shell_print("mag level: not collecting\r\n");
            return;
        }
        char cx[12], cy[12], radius[12], residual[12], vertical[12];
        fmt_tenths(cx, p.status.centre_ut[0]);
        fmt_tenths(cy, p.status.centre_ut[1]);
        fmt_tenths(radius, p.status.radius_ut);
        fmt_tenths(residual, p.status.residual_pct);
        fmt_tenths(vertical, p.status.vertical_spread_ut);
        snprintf(line, sizeof(line),
                 "mag level: %s samples=%lu turned=%u%% centre_ut=[%s %s] radius_ut=%s residual=%s%% vertical_ut=%s\r\n",
                 p.running ? "collecting" : "time limit reached", (unsigned long)p.samples,
                 (unsigned)p.status.turned_pct, cx, cy, radius, residual, vertical);
        shell_print(line);
        return;
    }
    if (strcmp(args, "level stop") == 0) {
        float shift[3];
        MagCalResult const r = mag_level_turn_finish(shift);
        shell_print("mag level: ");
        shell_print(r == MAG_CAL_POOR_FIT ? "not a clean circle (not level, or steel at that spot?), or off by too much"
                                          : mag_calibrate_result_name(r));
        shell_print("\r\n");
        if (r == MAG_CAL_OK) {
            snprintf(line, sizeof(line), "offset moved by [%ld %ld %ld] nT; in use now, param save keeps it\r\n",
                     (long)lroundf(shift[0] * 1000.0f), (long)lroundf(shift[1] * 1000.0f),
                     (long)lroundf(shift[2] * 1000.0f));
            shell_print(line);
        }
        return;
    }
    if (strcmp(args, "level cancel") == 0) {
        mag_level_turn_cancel();
        shell_print("mag level: cancelled, nothing changed\r\n");
        return;
    }
    shell_print("usage: mag calibrate start | status | stop | cancel; mag level start | status | stop | cancel\r\n");
}
#endif

#if HELM_HAS_SPI_NAND
/* `log`: the blackbox flash's logs (#127, lib/blackbox/log_storage.h). */
static void cmd_log(const char *args) {
#if HELM_FEATURE_BLACKBOX
    if (strcmp(args, "start") == 0 || strcmp(args, "stop") == 0 || strcmp(args, "status") == 0) {
        blackbox_command(args, shell_print);
        return;
    }
#endif
    /* The data goes out queued: the next flash page is read while USB sends
       the last (#43). */
    log_storage_command(args, shell_print, usb_cdc_write_queued);
}
#endif

/* `diag`: bench-only diagnostics live in lib/diag, apart from the
   operational commands here (.docs/cli.md). */
static void cmd_diag(const char *args) {
    diag_dispatch(args);
}

/* The CLI task: USB CDC, the shell over it, Helm's commands (`help`
   comes with the shell), then the shell's loop. Never returns. */
static void cli_task(void *arg) {
    (void)arg;

    usb_cdc_init();

    shell_init(usb_cdc_read, usb_cdc_write);
#if HELM_FEATURE_PARAMS_PERSIST
    cfg_live_init();
#endif

    /* Check every registration: a full table once dropped commands
       silently in aoa-boat-controller. */
    if (!shell_register("status", "show board name, uptime and reset cause", cmd_status)) {
        shell_print("WARNING: command table full, \"status\" NOT registered\r\n");
    }
#if HELM_HAS_ROM_BOOTLOADER_JUMP
    if (!shell_register("dfu", "reboot into the ROM bootloader", cmd_dfu)) {
        shell_print("WARNING: command table full, \"dfu\" NOT registered\r\n");
    }
#endif
    if (!shell_register("diag", "bench-only diagnostics -- see .docs/cli.md (try: diag pipeline / diag wedge)",
                         cmd_diag)) {
        shell_print("WARNING: command table full, \"diag\" NOT registered\r\n");
    }
#if HELM_FEATURE_PARAMS_PERSIST
    if (!shell_register("param", "persisted params -- param list | show <name> | set <name> <value>", cmd_param)) {
        shell_print("WARNING: command table full, \"param\" NOT registered\r\n");
    }
    if (!shell_register("cfg", "machine-readable (JSON lines) for the configurator -- see .docs/cli.md", cmd_cfg)) {
        shell_print("WARNING: command table full, \"cfg\" NOT registered\r\n");
    }
#endif
#if HELM_FEATURE_PARAMS_PERSIST && HELM_HAS_IMU
    if (!shell_register("imu", "imu calibrate -- gyro bias + level, boat still and level; imu accel 1|2 -- accel offset", cmd_imu)) {
        shell_print("WARNING: command table full, \"imu\" NOT registered\r\n");
    }
#endif
#if HELM_HAS_GPS_UART_TRANSPORT
    if (!shell_register("gps", "gps setup -- configure a u-blox M9/M10 for Helm and save it in the module", cmd_gps)) {
        shell_print("WARNING: command table full, \"gps\" NOT registered\r\n");
    }
#endif
#if HELM_HAS_EXT_I2C && HELM_FEATURE_PARAMS_PERSIST
    if (!shell_register("mag", "mag calibrate|level start|status|stop|cancel -- compass calibration, then a flat turn",
                        cmd_mag)) {
        shell_print("WARNING: command table full, \"mag\" NOT registered\r\n");
    }
#endif
#if HELM_HAS_SPI_NAND
    if (!shell_register("log", "blackbox -- log start | stop | status | list | read <n> <offset> <len> | erase | test <kB> | verify <n>", cmd_log)) {
        shell_print("WARNING: command table full, \"log\" NOT registered\r\n");
    }
#endif
    if (!shell_register("reboot", "reset the board (applies reboot-only params)", cmd_reboot)) {
        shell_print("WARNING: command table full, \"reboot\" NOT registered\r\n");
    }

    shell_task(NULL);
}

void cli_start(void) {
    xTaskCreate(cli_task, "cli", configMINIMAL_STACK_SIZE * 4, NULL, TASK_PRIO_BACKGROUND, NULL);
}

#endif /* HELM_FEATURE_CLI */
