# Start the Windows XP test VM (QEMU, TCG) without a window.
#
#   xpvm.ps1 -Qemu <qemu dir> -Disk <xp.qcow2> [-Iso <install.iso>] [-Data <dir>]
#            [-Mem 1024] [-Qmp 4444] [-Vnc 1]
#
# One CPU without SSE2 (pentium3: MMX + SSE1, as the Athlon XP), so the
# /arch:SSE build and the single-core scheduling are what the guest sees.
# -Iso boots the installer from CD; -Data attaches a host folder read-only as
# a FAT disk (QEMU vvfat) for the game files and builds. The screen is on
# VNC display :Vnc (port 5900+Vnc) and a QMP socket on localhost:Qmp, where
# xpvm_qmp.py takes screenshots and types keys. Prints the QEMU PID.
param(
    [Parameter(Mandatory)] [string]$Qemu,
    [Parameter(Mandatory)] [string]$Disk,
    [string]$Iso,
    [string]$Data,
    [int]$Mem = 1024,
    [int]$Qmp = 4444,
    [int]$Vnc = 1
)
$ErrorActionPreference = 'Stop'
$exe = Join-Path (Resolve-Path $Qemu) 'qemu-system-i386.exe'
$a = @('-display', 'none', '-vnc', "127.0.0.1:$Vnc",
       '-qmp', "tcp:127.0.0.1:$Qmp,server,nowait",
       '-machine', 'pc', '-cpu', 'pentium3', '-smp', '1', '-m', "$Mem",
       '-rtc', 'base=localtime', '-vga', 'std', '-usb', '-device', 'usb-tablet',
       '-nic', 'user,model=rtl8139',
       '-drive', "file=$((Resolve-Path $Disk).Path),format=qcow2,if=ide,index=0")
if ($Iso)  { $a += @('-drive', "file=$((Resolve-Path $Iso).Path),media=cdrom,if=ide,index=2", '-boot', 'order=dc') }
if ($Data) { $a += @('-drive', "file=fat:ro:$((Resolve-Path $Data).Path),format=raw,if=ide,index=1") }
$a = $a | ForEach-Object { if ($_ -match ' ') { '"' + $_ + '"' } else { $_ } }
$p = Start-Process $exe -ArgumentList $a -WorkingDirectory (Resolve-Path $Qemu) -PassThru -WindowStyle Hidden
$p.Id
