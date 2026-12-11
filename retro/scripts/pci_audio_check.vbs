' pci_audio_check.vbs - is a Creative sound card on the PCI bus, and what
' state does Windows hold for it?
'
'   cscript //nologo pci_audio_check.vbs [output.txt]
'
' Windows XP has no PowerShell; WMI and the registry answer the same
' questions from VBScript. It lists:
'   1. every PCI device Windows sees now (Win32_PnPEntity), Creative ones
'      (vendor 1102) marked, with their Device Manager error code;
'   2. the sound devices (Win32_SoundDevice);
'   3. every Creative PCI device the registry remembers (Enum\PCI), present
'      or not, with its driver service and ConfigFlags (disabled, needs a
'      reinstall, install failed).
' A card that is in 3 but not in 1 is no longer seen on the bus (not seated,
' slot or card fault, or switched off in the BIOS). A card in 1 with an
' error code has a driver or resource problem.
' Reads only; changes nothing.
Option Explicit

Dim out, fso, wmi, reg, items, it, n, crea, k
Set fso = CreateObject("Scripting.FileSystemObject")
If WScript.Arguments.Count > 0 Then
    Set out = fso.CreateTextFile(WScript.Arguments(0), True)
Else
    Set out = Nothing
End If

Sub P(s)
    WScript.Echo s
    If Not out Is Nothing Then out.WriteLine s
End Sub

Function ErrText(c)
    Select Case c
        Case 0: ErrText = "working"
        Case 1: ErrText = "not configured correctly"
        Case 3: ErrText = "driver corrupted or out of memory"
        Case 10: ErrText = "cannot start"
        Case 12: ErrText = "not enough free resources (IRQ/IO conflict)"
        Case 18: ErrText = "drivers must be reinstalled"
        Case 22: ErrText = "disabled"
        Case 24: ErrText = "not present, not working or drivers missing"
        Case 28: ErrText = "drivers not installed"
        Case 31: ErrText = "not working: Windows cannot load the drivers"
        Case 37: ErrText = "driver initialisation failed"
        Case 39: ErrText = "driver corrupted or missing"
        Case 43: ErrText = "stopped after reporting problems"
        Case Else: ErrText = "code " & c
    End Select
End Function

' What a Creative PCI device id is (vendor 1102).
Function CreativeKind(id)
    Dim u: u = UCase(id)
    CreativeKind = ""
    If InStr(u, "VEN_1102") = 0 Then Exit Function
    If InStr(u, "DEV_0002") > 0 Then
        CreativeKind = "EMU10K1 audio (SB Live! family, SB0060 is one)"
    ElseIf InStr(u, "DEV_7002") > 0 Then
        CreativeKind = "SB Live! game port"
    ElseIf InStr(u, "DEV_0004") > 0 Or InStr(u, "DEV_0008") > 0 Then
        CreativeKind = "Audigy audio"
    ElseIf InStr(u, "DEV_4001") > 0 Then
        CreativeKind = "Audigy FireWire"
    Else
        CreativeKind = "other Creative device"
    End If
End Function

Function FlagText(f)
    Dim s: s = ""
    If IsNull(f) Or IsEmpty(f) Then FlagText = "(none)": Exit Function
    If (f And 1) <> 0 Then s = s & " disabled"
    If (f And &H20) <> 0 Then s = s & " reinstall"
    If (f And &H40) <> 0 Then s = s & " failed-install"
    If (f And &H400) <> 0 Then s = s & " finish-install"
    If s = "" Then s = " ok"
    FlagText = "0x" & Hex(f) & s
End Function

P "pci_audio_check " & Now
Set wmi = GetObject("winmgmts:{impersonationLevel=impersonate}!\\.\root\cimv2")

P ""
P "== 1. PCI devices present now"
n = 0: crea = 0
Set items = wmi.ExecQuery("SELECT * FROM Win32_PnPEntity")
For Each it In items
    If UCase(Left(it.DeviceID, 4)) = "PCI\" Then
        n = n + 1
        k = CreativeKind(it.DeviceID)
        If k <> "" Then crea = crea + 1
        P IIf(k <> "", "** ", "   ") & it.Name & " | " & ErrText(it.ConfigManagerErrorCode) & _
          " | service " & it.Service & " | " & it.DeviceID & IIf(k <> "", " | " & k, "")
    End If
Next
P n & " PCI devices, " & crea & " of them Creative"

P ""
P "== 2. Sound devices"
Set items = wmi.ExecQuery("SELECT * FROM Win32_SoundDevice")
For Each it In items
    P "   " & it.Name & " | " & it.Manufacturer & " | " & ErrText(it.ConfigManagerErrorCode) & _
      " | " & it.DeviceID
Next

P ""
P "== 3. Creative PCI devices the registry remembers (Enum\PCI)"
Const HKLM = &H80000002
Dim base, keys, sub1, insts, inst, path, desc, svc, flags, found
Set reg = GetObject("winmgmts:{impersonationLevel=impersonate}!\\.\root\default:StdRegProv")
base = "SYSTEM\CurrentControlSet\Enum\PCI"
found = 0
If reg.EnumKey(HKLM, base, keys) = 0 And IsArray(keys) Then
    For Each sub1 In keys
        If InStr(UCase(sub1), "VEN_1102") > 0 Then
            If reg.EnumKey(HKLM, base & "\" & sub1, insts) = 0 And IsArray(insts) Then
                For Each inst In insts
                    path = base & "\" & sub1 & "\" & inst
                    reg.GetStringValue HKLM, path, "DeviceDesc", desc
                    reg.GetStringValue HKLM, path, "Service", svc
                    reg.GetDWORDValue HKLM, path, "ConfigFlags", flags
                    found = found + 1
                    P "   " & desc & " | service " & svc & " | ConfigFlags " & FlagText(flags) & _
                      " | " & sub1 & "\" & inst & " | " & CreativeKind(sub1) & _
                      IIf(PresentNow(sub1 & "\" & inst), " | present", " | NOT PRESENT NOW")
                Next
            End If
        End If
    Next
End If
P found & " Creative PCI entries in the registry"

P ""
If crea > 0 Then
    P "Result: a Creative card is on the PCI bus (see its state in part 1)."
ElseIf found > 0 Then
    P "Result: Windows knew a Creative card, but none is on the PCI bus now:" & _
      " the card is not detected (seating, slot, card fault, or off in the BIOS)."
Else
    P "Result: no Creative PCI device now or in the registry."
End If
If Not out Is Nothing Then out.Close

Function PresentNow(inst)
    Dim q, r
    PresentNow = False
    Set q = wmi.ExecQuery("SELECT DeviceID FROM Win32_PnPEntity")
    For Each r In q
        If UCase(r.DeviceID) = UCase("PCI\" & inst) Then PresentNow = True: Exit Function
    Next
End Function

Function IIf(c, a, b)
    If c Then IIf = a Else IIf = b
End Function
