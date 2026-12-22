@echo off

setlocal
set "image=%~dp0..\out\os.img"
if not "%~1"=="" set "image=%~f1"
if not exist "%image%" (
    echo Missing boot image. Run build.bat first.
    exit /b 1
)
qemu-system-i386.exe -cpu qemu32,+rdrand -rtc base=utc -vga std -drive "format=raw,file=%image%" -netdev user,id=net0 -device ne2k_isa,netdev=net0,mac=52:54:00:12:34:56
exit /b %errorlevel%
