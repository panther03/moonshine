"""Exercise the physical Wii power button and the actual kernel exit sequence."""

import ctypes
from itertools import product
from pathlib import Path
import subprocess
import tempfile
import unittest

from test_persistence_write_safety import function_body


ROOT = Path(__file__).resolve().parents[1]


class PowerButtonTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.kernel = (ROOT / "launcher/kernel/main.c").read_text()
        begin = cls.kernel.index("const bool powerPressed =")
        end = cls.kernel.index("GhostTraceLoadingService();", begin)
        dispatch = cls.kernel[begin:end]
        setup_start = cls.kernel.index("const bool fastPowerButton =")
        setup_end = cls.kernel.index("write32( HW_PPCIRQMASK", setup_start)
        setup = cls.kernel[setup_start:setup_end]
        power_gate = setup.split(";", 1)[0] + ";"
        fallback = function_body(cls.kernel, "if(reset_status == 0x7DEA")
        start = cls.kernel.rindex("if (!powerOff)", 0, cls.kernel.index("HIDClose();"))
        finish = cls.kernel.index("if (IsWiiU())", cls.kernel.index("ShutdownConsole();", start))
        teardown = cls.kernel[start:finish]
        restore_start = teardown.index("if (fastPowerButton)")
        restore_end = teardown.index("if (powerOff)", restore_start)
        restore = teardown[restore_start:restore_end]
        drain = cls.kernel[cls.kernel.index("static void DrainMoonshineSaves(void)"):
                           cls.kernel.index("// Moved to kernel/global.h")]
        cls.temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.temp.cleanup)
        work = Path(cls.temp.name)
        source = work / "power.cpp"
        common = (ROOT / "launcher/kernel/common.c").read_text()
        stm_buffers = common[common.index("static const char stm_imm"):common.index("void Shutdown(void)")]
        shutdown = function_body(common, "void ShutdownConsole(void)")
        close_files = "\n".join(
            function_body((ROOT / "launcher/kernel" / (module + ".c")).read_text(),
                          "void " + module + "Shutdown(void)")
            for module in ("SusamuneGhost", "SusamuneStateStorage")
        )
        source.write_text(r"""
#include "susamune/nintendont_cfg.h"
#define TIMEWARP_LIVE_RACING 1
#define PATCHALL 1
#define NULL nullptr
typedef unsigned u32;
enum {HW_GPIO_IN=1, GPIO_POWER=4, NIN_CFG_MEMCARDEMU=1, NIN_CFG_LOG=2, NIN_CFG_CFG_ON_USB=4,
      HW_GPIO_OUT=3, GPIO_SLOT_LED=8, HW_PPCSPEED=5, DI_Handle=10, DI_Thread=11,
      fatDevName=12, cfgDevName=13, HW_GPIO_INTLVL=14, HW_GPIO_INTMASK=15, HW_GPIO_INTFLAG=16,
      RESET_STATUS=17, HW_TIMER=18, NIN_CFG_NATIVE_SI=32};
unsigned binaryPending, binaryServed, settingsPending, settingsServed;
bool perpetuallyPending, isWiiU;
unsigned gpio, gpioLevel, gpioMask, gpioFlag, cfg, di, gpioReads, flagReads, count;
unsigned rebootCommand, resetCalls, Reboot;
void SysReset(){++resetCalls;}
void sync_after_write(void*, unsigned){}
const char *calls[64];
void note(const char *who){calls[count++]=who;}
bool SusamunePbPending(){return perpetuallyPending || binaryPending;}
bool SusamuneCfgPending(){return settingsPending;}
void SusamunePbService(){if(binaryPending)--binaryPending;++binaryServed;note("journal");}
void SusamuneCfgService(){--settingsPending;++settingsServed;note("ini");}
unsigned read32(unsigned reg) {
    if (reg == HW_GPIO_IN) { ++gpioReads; return gpio; }
    if (reg == HW_GPIO_INTFLAG) { ++flagReads; return gpioFlag; }
    if (reg == HW_GPIO_INTLVL) return gpioLevel;
    if (reg == HW_GPIO_INTMASK) return gpioMask;
    return 0;
}
void write32(unsigned reg, unsigned value) {
    if (reg == HW_GPIO_INTFLAG) gpioFlag &= ~value;
    if (reg == HW_GPIO_INTLVL) gpioLevel = value;
    if (reg == HW_GPIO_INTMASK) gpioMask = value;
    if (reg == RESET_STATUS) rebootCommand = value;
}
void mask32(unsigned reg, unsigned clear, unsigned set) { write32(reg, (read32(reg) & ~clear) | set); }
void clear32(unsigned reg, unsigned bits) { mask32(reg, bits, 0); }
void set32(unsigned reg, unsigned bits) { mask32(reg, 0, bits); }
bool ConfigGetConfig(unsigned key){return (cfg&key)!=0;}
bool IsWiiU(){return isWiiU;}
void DIFinishAsync(){++di;}
#define OP(fn) void fn(){note(#fn);}
OP(MoonshineNetBridgeRetire) OP(MoonshineNetShutdown) OP(HIDClose) OP(GhostServiceShutdown)
OP(DIUnregister) OP(UpdatePlaylog) OP(SusamuneStateStorageShutdown) OP(SusamuneGhostShutdown)
OP(GhostTraceStorageShutdown) OP(AGB_Save) OP(EXIShutdown) OP(closeLog) OP(BTE_Shutdown)
OP(NetworkUsbShutdown) OP(SDHCShutdown) OP(ShutdownConsole)
void IOS_Close(int){note("closeDI");}
void thread_cancel(int,int){note("stopDI");}
void f_mount(void*,int dev,int){note(dev==fatDevName?"unmount0":"unmount1");}
void free(int*){}
#define API extern "C" __declspec(dllexport)
""" + drain + r"""
API int drainSaves(unsigned journals, unsigned settings, bool repeating){
    count=binaryServed=settingsServed=0;
    binaryPending=journals;settingsPending=settings;perpetuallyPending=repeating;
    DrainMoonshineSaves();
    return binaryServed+(settingsServed<<8);
}
API int dispatch(int physical, int pulse, int optIn, int backwardsCompatWiiU,
                 int controller, int nativeControls) {
    gpio = physical ? GPIO_POWER : 0;
    gpioFlag = (pulse ? GPIO_POWER : 0) | 0x80;
    cfg = (optIn ? SUSAMUNE_NIN_CFG_POWER_BUTTON_SHUTDOWN : 0) |
          (nativeControls ? NIN_CFG_NATIVE_SI : 0);
    di = gpioReads = flagReads = rebootCommand = resetCalls = 0;
    isWiiU = backwardsCompatWiiU;
""" + power_gate + r"""
    bool powerOff = false, reboot_now = false;
    unsigned reset_status = controller ? 0x7DEA : 0;
    do {
""" + dispatch + fallback + r"""
    } while (false);
    if (gpioReads != 1 || flagReads != (fastPowerButton && !physical ? 1u : 0u)) return -1;
    if (reboot_now != (rebootCommand == 0x9DEA)) return -2;
    return (powerOff ? 1 : 0) | (di ? 2 : 0) |
           (resetCalls ? 4 : 0) | (reboot_now ? 8 : 0);
}
API int configureAndRestore(int originalLevel, int originalMask, int optIn, int wiiU) {
    gpioLevel = 0x10 | (originalLevel ? GPIO_POWER : 0);
    gpioMask = 0x20 | (originalMask ? GPIO_POWER : 0);
    gpioFlag = 0x40 | GPIO_POWER;
    cfg = optIn ? SUSAMUNE_NIN_CFG_POWER_BUTTON_SHUTDOWN : 0;
    isWiiU = wiiU;
""" + setup + r"""
    if (optIn && !wiiU) {
        if (gpioLevel != (0x10 | GPIO_POWER) || gpioMask != 0x20 || gpioFlag != 0x40) return 1;
        gpioFlag |= GPIO_POWER;
    }
""" + restore + r"""
    if (gpioLevel != (0x10 | (originalLevel ? GPIO_POWER : 0))) return 2;
    if (gpioMask != (0x20 | (originalMask ? GPIO_POWER : 0))) return 3;
    if (gpioFlag != (0x40 | (optIn && !wiiU ? 0 : GPIO_POWER))) return 4;
    return 0;
}
API unsigned cleanup(int powerOff, int usb, int separate, int agb, int card,
                     int log, unsigned journals, unsigned settings) {
    count=binaryServed=settingsServed=0;
    binaryPending=journals;settingsPending=settings;perpetuallyPending=false;
    bool UseUSB=usb, useAGB=agb, AGB_Loaded=agb, access_led=true;
    int mounts[2], *fatfs=mounts, *ConfigFatFS=separate?mounts+1:NULL;
    unsigned ori_ppcspeed=0, powerInterruptLevel=0, powerInterruptMask=0;
    const bool fastPowerButton = powerOff != 0;
    cfg=(card?NIN_CFG_MEMCARDEMU:0)|(log?NIN_CFG_LOG:0)|((usb!=separate)?NIN_CFG_CFG_ON_USB:0);
""" + teardown + r"""
    return count;
}
API const char *eventAt(unsigned i){return calls[i];}

namespace Hardware {
typedef unsigned char u8;
typedef int s32;
#define ALIGNED(n) __attribute__((aligned(n)))
enum {HW_IPC_ARMCTRL=0x0D800004, HW_RESETS=0x0D800194};
unsigned step, bad;
void dbgprintf(const char *){}
unsigned read32(unsigned){++bad;return 0;}
void write32(unsigned reg, unsigned value) {
    if (step++ != 0 || reg != HW_IPC_ARMCTRL || value != 0x36) ++bad;
}
int IOS_Open(const char *path, int mode) {
    if (step++ != 1 || mode != 0) ++bad;
    const char *wanted = "/dev/stm/immediate";
    while (*path && *path == *wanted) { ++path; ++wanted; }
    if (*path != *wanted) ++bad;
    return 17;
}
int IOS_Ioctl(int file, unsigned request, const void *in, unsigned inLength,
              void *out, unsigned outLength) {
    if (step++ != 2 || file != 17 || request != 0x2003 || inLength != 32 ||
        outLength != 32 || !in || !out || in == out ||
        (reinterpret_cast<__UINTPTR_TYPE__>(in) & 31u) ||
        (reinterpret_cast<__UINTPTR_TYPE__>(out) & 31u)) ++bad;
    return 0;
}
void recordDelay(unsigned ms) {
    if (step++ != 3 || ms != 100) ++bad;
}
// Stop the host copy at the hardware shutdown wait.
#define mdelay(ms) return recordDelay(ms)
""" + stm_buffers + shutdown + r"""
#undef mdelay
#undef ALIGNED
}
API unsigned standby(int wiiU) {
    isWiiU = wiiU;
    Hardware::step = Hardware::bad = 0;
    Hardware::ShutdownConsole();
    return Hardware::step | (Hardware::bad << 8);
}

namespace Archives {
enum { FR_OK };
bool FileOpen, IoFileOpen;
unsigned File, IoFile, attempts, closed;
int f_close(unsigned *file) {
    ++attempts;
    closed |= file == &File ? 1u : 2u;
    return FR_OK;
}
""" + close_files + r"""
}
API unsigned closeArchives(unsigned open) {
    using namespace Archives;
    FileOpen = (open & 1u) != 0; IoFileOpen = (open & 2u) != 0;
    attempts = closed = 0;
    for (unsigned i=0; i<2; ++i) {
        Archives::SusamuneStateStorageShutdown();
        Archives::SusamuneGhostShutdown();
    }
    return closed | (attempts << 8);
}
""", encoding="ascii")
        dll = source.with_suffix(".dll")
        subprocess.run([str(ROOT / "toolchain/clang++.exe"), "--target=x86_64-pc-windows-msvc",
                        "-shared", "-nostdlib", "-fuse-ld=lld", "-Wl,/noentry", "-O2",
                        "-I", str(ROOT / "include"), str(source), "-o", str(dll)], check=True)
        cls.lib = ctypes.CDLL(str(dll))
        cls.lib.drainSaves.argtypes = [ctypes.c_uint, ctypes.c_uint, ctypes.c_bool]
        cls.lib.eventAt.restype = ctypes.c_char_p
        cls.addClassCleanup(lambda: ctypes.windll.kernel32.FreeLibrary(ctypes.c_void_p(cls.lib._handle)))

    def test_power_toggle_keeps_legacy_reset_when_off(self):
        for gpio, setting, wii_u, controller, native in product((0, 1), repeat=5):
            if gpio and setting and not wii_u:
                expected = 3
            elif gpio or controller:
                expected = 6 if native else 8
            else:
                expected = 0
            with self.subTest(gpio=gpio, setting=setting, wii_u=wii_u,
                              controller=controller, native=native):
                self.assertEqual(self.lib.dispatch(gpio, 0, setting, wii_u, controller, native),
                                 expected)

    def test_released_power_tap_only_uses_the_opt_in_shutdown(self):
        for setting, wii_u, native in product((0, 1), repeat=3):
            with self.subTest(setting=setting, wii_u=wii_u, native=native):
                self.assertEqual(self.lib.dispatch(0, 1, setting, wii_u, 0, native),
                                 3 if setting and not wii_u else 0)

    def test_gpio_arming_discards_stale_power_and_restores_only_its_own_bits(self):
        for level, mask, setting, wii_u in product((0, 1), repeat=4):
            with self.subTest(level=level, mask=mask, setting=setting, wii_u=wii_u):
                self.assertEqual(self.lib.configureAndRestore(level, mask, setting, wii_u), 0)

    def test_kernel_standby_issues_the_stock_ios_shutdown_request(self):
        for wii_u in (0, 1):
            with self.subTest(wii_u=wii_u):
                self.assertEqual(self.lib.standby(wii_u), 4)

    def test_drains_published_journals_without_unbounded_shutdown_work(self):
        self.assertEqual(self.lib.drainSaves(0, 0, False), 0)
        self.assertEqual(self.lib.drainSaves(3, 0, False), 3)
        self.assertEqual(self.lib.drainSaves(6, 1, False), 0x106)
        self.assertEqual(self.lib.drainSaves(0, 1, True), 0x106)

    def test_only_open_archive_files_are_closed_and_only_once(self):
        for mask, calls in ((0, 0), (1, 1), (2, 1), (3, 2)):
            self.assertEqual(self.lib.closeArchives(mask), mask | (calls << 8))

    def events(self, *args):
        return [self.lib.eventAt(i).decode() for i in range(self.lib.cleanup(*args))]

    def test_idle_direct_shutdown_uses_the_single_sd_device(self):
        self.assertEqual(self.events(1, 0, 0, 0, 0, 0, 0, 0), [
            "closeDI", "stopDI", "DIUnregister", "SusamuneStateStorageShutdown",
            "SusamuneGhostShutdown", "GhostTraceStorageShutdown",
            "unmount0", "SDHCShutdown", "ShutdownConsole",
        ])

    def test_direct_shutdown_flushes_pending_writes_before_both_storage_devices(self):
        prefix = ["closeDI", "stopDI", "DIUnregister", "journal", "journal", "ini",
                  "SusamuneStateStorageShutdown", "SusamuneGhostShutdown", "GhostTraceStorageShutdown",
                  "AGB_Save", "EXIShutdown", "closeLog", "unmount0", "unmount1"]
        for usb, drivers in ((0, ["SDHCShutdown", "NetworkUsbShutdown"]),
                             (1, ["NetworkUsbShutdown", "SDHCShutdown"])):
            with self.subTest(usb=usb):
                self.assertEqual(self.events(1, usb, 1, 1, 1, 1, 2, 1),
                                 prefix + drivers + ["ShutdownConsole"])

    def test_normal_exit_keeps_the_loader_teardown(self):
        self.assertEqual(self.events(0, 1, 0, 0, 1, 0, 1, 1), [
            "MoonshineNetBridgeRetire", "MoonshineNetShutdown", "HIDClose", "GhostServiceShutdown",
            "closeDI", "stopDI", "DIUnregister", "journal", "ini", "UpdatePlaylog", "EXIShutdown",
            "BTE_Shutdown", "unmount0", "NetworkUsbShutdown",
        ])

    def test_power_snapshot_precedes_background_io_and_launcher_forwards_preference(self):
        begin = self.kernel.index("const bool powerPressed =")
        self.assertLess(begin, self.kernel.index("MoonshineNetBridgeService();", begin))
        self.assertLess(begin, self.kernel.index("if(StorageReadPending())", begin))
        self.assertEqual(self.kernel.count("read32(HW_GPIO_IN) & GPIO_POWER"), 1)
        settings = (ROOT / "launcher/loader/source/SusamuneIni.c").read_text()
        self.assertIn('strcmp(key, "power_button_shutdown")', settings)
        self.assertIn('power_button_shutdown = %u', settings)
        menu = (ROOT / "launcher/loader/source/SusamuneMenu.c").read_text()
        self.assertIn("if (gIni.powerButtonShutdown && !IsWiiU())", menu)


if __name__ == "__main__":
    unittest.main()
