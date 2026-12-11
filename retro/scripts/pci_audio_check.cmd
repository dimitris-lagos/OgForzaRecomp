@echo off
rem Is the Creative card on the PCI bus? Writes runs\pci_audio.txt next to this file.
if not exist "%~dp0runs" mkdir "%~dp0runs"
cscript //nologo "%~dp0pci_audio_check.vbs" "%~dp0runs\pci_audio.txt"
pause
