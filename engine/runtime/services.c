// Copyright (c) 2026 Koppile contributors (MIT).
// The services the game can reach: named ports and sm: services. A service not listed here still works: sm: hands out
// a session whose every command is logged (ipc.c), which is how the list of what's needed grows.
#include "ipc.h"

void services_init(void) {
    ipc_register("sm:", &sm_iface);
    ipc_register("fsp-srv", &fsp_iface);
    ipc_register("appletOE", &applet_oe_iface);
    ipc_register("apm", &apm_iface);
    ipc_register("lm", &lm_iface);
    ipc_register("pctl", &pctl_iface);
    ipc_register("pctl:a", &pctl_iface);
    ipc_register("pctl:s", &pctl_iface);
    ipc_register("pctl:r", &pctl_iface);
    ipc_register("aoc:u", &aoc_iface);
    ipc_register("vi:m", &vi_iface);
    ipc_register("vi:s", &vi_iface);
    ipc_register("vi:u", &vi_iface);
    ipc_register("nvdrv", &nvdrv_iface);
    ipc_register("nvdrv:a", &nvdrv_iface);
    ipc_register("nvdrv:s", &nvdrv_iface);
    ipc_register("nvdrv:t", &nvdrv_iface);
    ipc_register("hid", &hid_iface);
    ipc_register("set", &set_iface);
    ipc_register("acc:u0", &acc_iface);
    ipc_register("time:u", &time_iface);
    ipc_register("time:a", &time_iface);
    ipc_register("time:s", &time_iface);
    ipc_register("audren:u", &audren_iface);
    ipc_register("prepo:u", &prepo_iface);
    ipc_register("audout:u", &audout_iface);
}
