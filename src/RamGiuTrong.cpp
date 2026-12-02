// RamGiuTrong - giu RAM trong khong cham day bang cach tu don bo dem dia (nhu lenh `purge`).
//
// Ly do (02/12/2026, HP Victus Ryzen 7445HS): o SSD USB (RTL9201 tren xHCI AMD 1022:15BB) chet dung luc
// RAM trong cham day va macOS phai tu thu hoi trang bo dem. Giai phong bo dem chu dong thi an toan
// (da chung minh bang tools/don_bo_dem.pl trong Recovery). Kext chay ca trong trinh cai cua Apple va
// macOS dung hang ngay, noi script khong chay duoc.
//
// Cach lam = y het vfs_purge() cua xnu (bsd/vfs/vfs_syscalls.c):
//   vfs_iterate -> vnode_iterate(VNODE_WAIT | VNODE_ITERATE_ALL) -> ubc_msync(PUSHALL | INVALIDATE)
// Ham dung deu la KPI: vfs_iterate/vnode_iterate/ubc_msync/ubc_getsize (kpi.bsd),
// sysctlbyname (kpi.libkern), IOSleep/IOCreateThread/PE_parse_boot_argn/IOLog (kpi.iokit).
//
// Boot-arg: ramtrong=<so trang 4 KB>  nguong don (mac dinh 35% RAM); ramtrong=0 tat han.
// Trang thai: sysctl debug.ramgiutrong (so lan don), dmesg co dong "RamGiuTrong:".

#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <sys/sysctl.h>
#include <sys/mount.h>
#include <sys/vnode.h>
#include <sys/ubc.h>
#include <pexpert/pexpert.h>

class RamGiuTrong : public IOService {
    OSDeclareDefaultStructors(RamGiuTrong)
public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
};

OSDefineMetaClassAndStructors(RamGiuTrong, IOService)

static volatile bool gStop = false;
static volatile bool gThreadRunning = false;
static uint32_t gArgThreshold = UINT32_MAX;   // UINT32_MAX = khong co boot-arg
static int gPurges = 0;

SYSCTL_INT(_debug, OID_AUTO, ramgiutrong, CTLFLAG_RD | CTLFLAG_LOCKED, &gPurges, 0, "RamGiuTrong: so lan don bo dem");

static bool readU32(const char *name, uint32_t *out) {
    uint32_t v = 0;
    size_t len = sizeof(v);
    if (sysctlbyname(name, &v, &len, nullptr, 0) != 0 || len != sizeof(v)) return false;
    *out = v;
    return true;
}

static int purgeVnode(vnode_t vp, void *) {
    ubc_msync(vp, 0, ubc_getsize(vp), nullptr, UBC_PUSHALL | UBC_INVALIDATE);
    return VNODE_RETURNED;
}

static int purgeMount(mount_t mp, void *) {
    vnode_iterate(mp, VNODE_WAIT | VNODE_ITERATE_ALL, purgeVnode, nullptr);
    return VFS_RETURNED;
}

static void worker(void *) {
    gThreadRunning = true;

    // Kext nap som (OSBundleRequired=Root): doi cay sysctl san sang.
    uint64_t mem = 0;
    size_t len = sizeof(mem);
    for (int i = 0; i < 120 && !gStop; i++) {
        len = sizeof(mem);
        if (sysctlbyname("hw.memsize", &mem, &len, nullptr, 0) == 0 && mem != 0) break;
        IOSleep(1000);
    }
    uint32_t threshold = gArgThreshold;
    if (threshold == UINT32_MAX) threshold = (uint32_t)(mem / 4096 / 100 * 35);   // 35% RAM
    IOLog("RamGiuTrong: bat dau, RAM %llu MB, don khi trong < %u trang (%u MB)\n",
          mem >> 20, threshold, threshold / 256);

    while (!gStop && threshold != 0) {
        uint32_t before = 0;
        if (readU32("vm.page_free_count", &before) && before < threshold) {
            vfs_iterate(0, purgeMount, nullptr);
            gPurges++;
            uint32_t after = 0;
            readU32("vm.page_free_count", &after);
            if (gPurges <= 20 || gPurges % 100 == 0)
                IOLog("RamGiuTrong: don lan %d: trong %u -> %u trang\n", gPurges, before, after);
            IOSleep(3000);   // cho bo dem kip giam truoc khi do lai
        }
        IOSleep(1000);
    }
    gThreadRunning = false;
}

bool RamGiuTrong::start(IOService *provider) {
    if (!IOService::start(provider)) return false;
    uint32_t arg = 0;
    if (PE_parse_boot_argn("ramtrong", &arg, sizeof(arg))) gArgThreshold = arg;
    if (gArgThreshold == 0) {
        IOLog("RamGiuTrong: tat boi boot-arg ramtrong=0\n");
        return true;
    }
    sysctl_register_oid(&sysctl__debug_ramgiutrong);
    gStop = false;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    if (!IOCreateThread(worker, nullptr)) {
#pragma clang diagnostic pop
        IOLog("RamGiuTrong: khong tao duoc luong\n");
        sysctl_unregister_oid(&sysctl__debug_ramgiutrong);
        return false;
    }
    registerService();
    return true;
}

void RamGiuTrong::stop(IOService *provider) {
    gStop = true;
    for (int i = 0; i < 100 && gThreadRunning; i++) IOSleep(100);
    if (gArgThreshold != 0) sysctl_unregister_oid(&sysctl__debug_ramgiutrong);
    IOService::stop(provider);
}
