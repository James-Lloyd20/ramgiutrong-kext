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
CF="$T -mkernel -fapple-kext -fno-builtin -fno-common -fno-exceptions -fno-rtti -O2 -Wall
    -DKERNEL -DDRIVER_PRIVATE -DAPPLE -DNeXT -I$SDK/Headers"
clang -x c $CF -c src/kmod_info.c -o "$B/kmod_info.o"
clang++ -x c++ -std=c++17 $CF -c src/RamGiuTrong.cpp -o "$B/RamGiuTrong.o"
clang++ $T -nostdlib -Xlinker -kext "$B/RamGiuTrong.o" "$B/kmod_info.o" \
    "$LIBKMOD" -lcc_kext -o "$K/Contents/MacOS/RamGiuTrong"
cp Info.plist "$K/Contents/Info.plist"

echo "== Tu kiem =="
plutil -lint "$K/Contents/Info.plist"
otool -hv "$K/Contents/MacOS/RamGiuTrong" | tee "$B/otool.txt"
grep -q KEXTBUNDLE "$B/otool.txt" || { echo "LOI: khong phai MH_KEXT_BUNDLE"; exit 1; }
echo "-- Ky hieu chua giai (phai la KPI):"; nm -u "$K/Contents/MacOS/RamGiuTrong" | tee "$B/undef.txt"
kextlibs -undef-symbols -unsupported "$K" 2>&1 | tee "$B/kextlibs.txt"
if grep -qi 'undefined\|not found' "$B/kextlibs.txt"; then echo "LOI: co ky hieu khong co trong KPI"; exit 1; fi
shasum -a 256 "$K/Contents/MacOS/RamGiuTrong"
(cd "$B" && ditto -c -k --keepParent RamGiuTrong.kext RamGiuTrong.kext.zip)
echo "XONG: $B/RamGiuTrong.kext.zip"
