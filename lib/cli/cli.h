#ifndef HELM_CLI_H
#define HELM_CLI_H

/* CLI (#1): lib/shell over lib/usb_cdc, with Helm's commands (`status`,
   `dfu`, `param`, `cfg`, `imu`, `diag`, `reboot`). Touches no registers
   itself. Built and started only with HELM_FEATURE_CLI. */
void cli_start(void);

#endif /* HELM_CLI_H */
