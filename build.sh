#!/bin/sh
# Build RamGiuTrong.kext tren macOS (Xcode command line tools). Dung trong GitHub Actions.
# Tu kiem: loai file KEXTBUNDLE, plist hop le, moi ky hieu chua giai deu co trong KPI cua he thong (kextlibs).
set -eu
cd "$(dirname "$0")"
SDK="${SDK:-MacKernelSDK}"
[ -d "$SDK" ] || git clone --depth 1 https://github.com/acidanthera/MacKernelSDK "$SDK"
echo "MacKernelSDK commit: $(git -C "$SDK" rev-parse HEAD)"

# x86_64 chi can libkmod.a (c_start: _start goi _realmain); cplus_start chi danh cho i386/ppc,
# kernel x86_64 tu khoi tao C++ cho kext (MacKernelSDK Library/kmod/README).
LIBKMOD="$SDK/Library/x86_64/libkmod.a"
[ -f "$LIBKMOD" ] || { echo "Khong thay $LIBKMOD"; exit 1; }

B=build; K="$B/RamGiuTrong.kext"
rm -rf "$B"; mkdir -p "$K/Contents/MacOS"
T="-target x86_64-apple-macos10.15"
CF="$T -mkernel -fno-builtin -fno-common -O2 -Wall -DKERNEL -DDRIVER_PRIVATE -DAPPLE -DNeXT -I$SDK/Headers"
clang -x c $CF -c src/kmod_info.c -o "$B/kmod_info.o"
clang++ -x c++ -std=c++17 $CF -fapple-kext -fno-exceptions -fno-rtti -c src/RamGiuTrong.cpp -o "$B/RamGiuTrong.o"
# -no_fixup_chains: kext phai dung relocation co dien (OpenCore/kernel tu link), khong dung chained fixups cua dyld
clang++ $T -nostdlib -Xlinker -kext -Xlinker -no_fixup_chains "$B/RamGiuTrong.o" "$B/kmod_info.o" \
    "$LIBKMOD" -lcc_kext -o "$K/Contents/MacOS/RamGiuTrong"
cp Info.plist "$K/Contents/Info.plist"
BIN="$K/Contents/MacOS/RamGiuTrong"

echo "== Tu kiem =="
plutil -lint "$K/Contents/Info.plist"
otool -hv "$BIN" | tee "$B/otool.txt"
grep -q KEXTBUNDLE "$B/otool.txt" || { echo "LOI: khong phai MH_KEXT_BUNDLE"; exit 1; }
otool -l "$BIN" | grep ' cmd ' | sort | uniq -c | tee "$B/loadcmds.txt"
if grep -q 'LC_DYLD_CHAINED_FIXUPS\|LC_DYLD_INFO' "$B/loadcmds.txt"; then echo "LOI: co dyld fixups"; exit 1; fi
# Ky hieu chua giai phai nam trong danh sach export KPI cua xnu (kextlibs khong chay tren may ARM cua GitHub)
XNU_TAG=xnu-12377.121.6
for f in BSDKernel IOKit Libkern Mach Unsupported BSDKernel.x86_64 IOKit.x86_64 Libkern.x86_64 Mach.x86_64 Unsupported.x86_64; do
    curl -fsSL "https://raw.githubusercontent.com/apple-oss-distributions/xnu/$XNU_TAG/config/$f.exports"
done | sed 's/:.*//' | tr -d '\r' | sort -u > "$B/kpi.txt"
[ "$(wc -l < "$B/kpi.txt")" -gt 1000 ] || { echo "LOI: khong tai duoc danh sach KPI"; exit 1; }
nm -u "$BIN" | sort -u > "$B/undef.txt"
# O du phong vtable (_RESERVED...) khong can export: kxld/OpenCore tu va (padslot)
comm -23 "$B/undef.txt" "$B/kpi.txt" | grep -v "_RESERVED" > "$B/thieu.txt" || true
echo "Ky hieu chua giai: $(wc -l < "$B/undef.txt"), khong co trong KPI ($XNU_TAG): $(wc -l < "$B/thieu.txt")"
if [ -s "$B/thieu.txt" ]; then cat "$B/thieu.txt"; echo "LOI: co ky hieu ngoai KPI"; exit 1; fi
grep -E '^_(vfs_iterate|vnode_iterate|ubc_msync|sysctlbyname|IOCreateThread|max_mem|sysctl__vm_children)$' "$B/undef.txt"
shasum -a 256 "$BIN" | tee "$B/sha256.txt"
(cd "$B" && ditto -c -k --keepParent RamGiuTrong.kext RamGiuTrong.kext.zip)
echo "XONG: $B/RamGiuTrong.kext.zip"
