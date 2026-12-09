# LiveProg Studio ko doosre Windows PC par chalane ki guide

Yeh guide **ready-built app ko doosre computer par chalane** ke liye hai. App ko source se build karna zaroori nahi.

## 1. Development PC par Release build banayein

Repository folder mein PowerShell kholkar:

```powershell
git pull --ff-only origin arena/66f09d0b-liveprogstudio-desktop
cmake --build build-vs2026 --config Release --target LiveProgStudio --parallel
```

Build ke baad yeh folder taiyaar hoga:

```text
build-vs2026\Release\
```

## 2. Pura Release folder transfer karein

`build-vs2026\Release` ko ZIP karein aur USB, network, ya apne pasand ke file-transfer tareeqe se doosre PC par bhejein. **Sirf `LiveProgStudio.exe` copy na karein.** Pura folder saath hona chahiye, khaaskar:

```text
Release\
  LiveProgStudio.exe
  lp_dsp_api.h
  scripts\
    Liveprog\
      ... .eel files ...
```

Doosre PC par ZIP extract karke `LiveProgStudio.exe` chalayein. Folder ko ek hi jagah par rakhein; `scripts` aur `lp_dsp_api.h` ko EXE se alag na karein.

> `installer\install.cmd` source repository ke local build-folder path ko use karta hai. Sirf app transfer karne ke liye Release folder ko ZIP karna sabse seedha tareeqa hai.

## 3. Kya install karna zaroori hai?

### EEL / JSFX scripts chalane ke liye

- Windows 10 ya Windows 11, 64-bit.
- Alag se Visual Studio, CMake, Git, ya Visual C++ Redistributable install karne ki zaroorat nahi honi chahiye. App static C/C++ runtime ke saath build hoti hai.
- Audio sunne ke liye Windows mein playback device (speakers/headphones) select aur available hona chahiye.

### C++ DSP ka **Build & Run** use karne ke liye

Doosre PC par compiler bhi install karein:

- Visual Studio 2022/2026 **ya** Visual Studio Build Tools.
- Installer mein **Desktop development with C++** workload.
- MSVC x64/x86 build tools (app x64 compiler use karta hai) aur Windows SDK.

Yeh compiler sirf C++ DSP ko app ke andar compile karne ke liye chahiye; EEL scripts chalane ke liye nahi. Install ke baad LiveProg Studio band karke dobara kholein.

## 4. Project ko save aur dobara kholna

- C++ source ko editor ke **Save** button ya `Ctrl+S` se `.cpp` file ke roop mein save karein.
- Saved file Release folder ke andar hona zaroori nahi; use apni project files ke liye ek alag folder mein rakhein.
- Doosre PC par pehli baar **File → Open DSP Source...** se apni `.cpp` file kholiye. Recent build us PC par last opened source ka path yaad rakhti hai; app ko normal tareeqe se band karke dobara kholne par wahi file phir khulni chahiye, agar file abhi bhi usi path par maujood ho.
- Sirf editor mein kiye gaye **unsaved changes** transfer/restore nahi hote. Transfer se pehle source file save karein aur `.cpp` file bhi doosre PC par copy karein.

## 5. Agar C++ Build & Run fail ho

Visual Studio/Build Tools mein C++ workload aur MSVC x64 components installed hain ya nahi check karein. Agar compiler install nahi hai, EEL tab phir bhi chal sakte hain; C++ tab ko compile karne ke liye MSVC chahiye.
