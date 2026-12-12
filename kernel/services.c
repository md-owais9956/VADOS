/* Post-core bring-up: background services, storage, network, shell, GUI. */
#include "services.h"
#include "blockdev.h"
#include "boot.h"
#include "droids.h"
#include "gui.h"
#include "log.h"
#include "net.h"
#include "pci.h"
#include "process.h"
#include "selftest.h"
#include "shell.h"
#include "sound.h"
#include "tty.h"
#include "vfs.h"

static void mount_storage(void)
{
    ata_init();
    size_t n = blockdev_count();
    if (n == 0) {
        klog_warn("ARCHIVES: no storage device - persistent storage unavailable");
        return;
    }
    vfs_mkdir("/disk", "/");
    for (size_t i = 0; i < n; i++) {
        struct blockdev *dev = blockdev_get(i);
        if (fat32_mount(dev, "/disk") == 0)
            return;
    }
    klog_warn("ARCHIVES: no FAT32 volume found on %zu device(s) - /disk not mounted", n);
}

void services_start(void)
{
    process_init();
    vfs_mkdir("/tmp", "/");
    pci_init();
    mount_storage();
    sound_init();
    net_init();
    droids_autostart();
    console_start_thread();

    if (cmdline_has("selftest")) {
        selftest_start_boot();
        return;
    }
    shell_spawn(console_tty(), "imperial-shell", true);
    if (cmdline_has("gui")) {
        int r = gui_start();
        if (r < 0)
            klog_warn("COMMAND CENTER: desktop not started (%d) - staying in text console", r);
    }
}
