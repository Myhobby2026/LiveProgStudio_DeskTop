Set sh = CreateObject("WScript.Shell")
Set lnk = sh.CreateShortcut(WScript.Arguments(1))
lnk.TargetPath = WScript.Arguments(0)
lnk.WorkingDirectory = WScript.Arguments(2)
lnk.IconLocation = WScript.Arguments(3)
lnk.Description = "LiveProg Studio - EEL2 DSP script IDE"
lnk.Save
