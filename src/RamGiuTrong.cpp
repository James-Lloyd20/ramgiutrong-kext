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
#include <libkern/libkern.h>

class RamGiuTrong : public IOService {
    OSDeclareDefaultStructors(RamGiuTrong)
public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
};

OSDefineMetaClassAndStructors(RamGiuTrong, IOService)

extern "C" uint64_t max_mem;   // kpi.unsupported: tong RAM (byte)

static volatile bool gStop = false;
static volatile bool gThreadRunning = false;
static uint32_t gArgThreshold = UINT32_MAX;   // UINT32_MAX = khong co boot-arg
static int gPurges = 0;
// v1.0.0 (02/12) nap duoc nhung khong don lan nao, log khoi dong bi troi khoi dmesg -> them sysctl trang thai:
// tt: 1 luong chay, 2 tim thay bien dem trang trong, 3 dung sysctlbyname (du phong), 4 dang vong lap,
//     8 khong doc duoc RAM trong, 9 nguong = 0 (tat)
static int gState = 0, gThresholdS = 0, gLastFree = 0, gLastErr = 0;
SYSCTL_INT(_debug, OID_AUTO, ramgiutrong, CTLFLAG_RD | CTLFLAG_LOCKED, &gPurges, 0, "RamGiuTrong: so lan don bo dem");
SYSCTL_INT(_debug, OID_AUTO, ramgiutrong_tt, CTLFLAG_RD | CTLFLAG_LOCKED, &gState, 0, "RamGiuTrong: trang thai");
SYSCTL_INT(_debug, OID_AUTO, ramgiutrong_nguong, CTLFLAG_RD | CTLFLAG_LOCKED, &gThresholdS, 0, "RamGiuTrong: nguong (trang)");
SYSCTL_INT(_debug, OID_AUTO, ramgiutrong_trong, CTLFLAG_RD | CTLFLAG_LOCKED, &gLastFree, 0, "RamGiuTrong: so trang trong doc lan cuoi");
SYSCTL_INT(_debug, OID_AUTO, ramgiutrong_loi, CTLFLAG_RD | CTLFLAG_LOCKED, &gLastErr, 0, "RamGiuTrong: loi sysctlbyname cuoi");

static struct sysctl_oid *gOids[] = {
    &sysctl__debug_ramgiutrong, &sysctl__debug_ramgiutrong_tt, &sysctl__debug_ramgiutrong_nguong,
    &sysctl__debug_ramgiutrong_trong, &sysctl__debug_ramgiutrong_loi};

// Doc thang bien vm_page_free_count qua oid "vm.page_free_count" (SYSCTL_UINT, arg1 = &vm_page_free_count,
// xnu bsd/vm/vm_unix.c) - khong can goi sysctl moi giay. sysctl__vm_children la KPI (kpi.bsd).
static volatile unsigned int *gFreePtr = nullptr;
static void findFreeCounter() {
    struct sysctl_oid *o;
    SLIST_FOREACH(o, &sysctl__vm_children, oid_link) {
        if (o->oid_name && strcmp(o->oid_name, "page_free_count") == 0 && o->oid_arg1) {
            gFreePtr = (volatile unsigned int *)o->oid_arg1;
            return;
        }
    }
}

static bool readFree(uint32_t *out) {
    if (gFreePtr) { *out = *gFreePtr; return true; }
    uint32_t v = 0;
    size_t len = sizeof(v);
    int e = sysctlbyname("vm.page_free_count", &v, &len, nullptr, 0);
    if (e != 0 || len != sizeof(v)) { gLastErr = e ? e : -1; return false; }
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
    gState = 1;

    uint64_t mem = max_mem;
    uint32_t threshold = gArgThreshold;
    if (threshold == UINT32_MAX) threshold = (uint32_t)(mem / 4096 / 100 * 35);   // 35% RAM
    gThresholdS = (int)threshold;
    if (threshold == 0) { gState = 9; gThreadRunning = false; return; }

    // Oid vm.* co the dang ky sau khi kext nap: thu tim trong 120 giay, khong thay thi dung sysctlbyname.
    for (int i = 0; i < 120 && !gStop && !gFreePtr; i++) {
        findFreeCounter();
        if (!gFreePtr) IOSleep(1000);
    }
    gState = gFreePtr ? 2 : 3;
    IOLog("RamGiuTrong: bat dau, RAM %llu MB, don khi trong < %u trang (%u MB), tt=%d\n",
          mem >> 20, threshold, threshold / 256, gState);

    gState = 4;
    while (!gStop) {
        uint32_t before = 0;
        if (!readFree(&before)) { gState = 8; IOSleep(2000); continue; }
        gState = 4;
        gLastFree = (int)before;
        if (before < threshold) {
            vfs_iterate(0, purgeMount, nullptr);
            gPurges++;
            uint32_t after = 0;
            readFree(&after);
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
    for (auto *o : gOids) sysctl_register_oid(o);
    gStop = false;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    if (!IOCreateThread(worker, nullptr)) {
#pragma clang diagnostic pop
        IOLog("RamGiuTrong: khong tao duoc luong\n");
        for (auto *o : gOids) sysctl_unregister_oid(o);
        return false;
    }
    registerService();
    return true;
}

void RamGiuTrong::stop(IOService *provider) {
    gStop = true;
    for (int i = 0; i < 100 && gThreadRunning; i++) IOSleep(100);
    if (gArgThreshold != 0) for (auto *o : gOids) sysctl_unregister_oid(o);
    IOService::stop(provider);
}
