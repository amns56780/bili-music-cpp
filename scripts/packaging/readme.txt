bilimusic desktop (C++/Dear ImGui) - portable build
====================================================

Run:
  double-click bilimusic.exe  (or bilimusic.bat)

The VLC playback core is bundled in the vlc\ folder - you do NOT need to
install VLC separately. If vlc\ is missing, the app falls back to a system
installed VLC (C:\Program Files\VideoLAN\VLC).

Data (shared with the Java version):
  %USERPROFILE%\.bilimusic\settings.json   - settings (volume, window, cache range)
  %USERPROFILE%\.bilimusic\playlists.json  - playlists (Java schema)
  %USERPROFILE%\.bilimusic\cache\          - full-song playback cache
  %USERPROFILE%\.bilimusic\downloads\      - downloaded songs

Installer:
  bilimusic-cpp-setup.exe is a modern NSIS wizard:
    - per-user install (no admin / UAC), default %LOCALAPPDATA%\Programs\bilimusic
    - Start Menu shortcut, optional desktop shortcut
    - "Apps & Features" uninstall entry; silent: /S (optionally /D=<dir>)
  To uninstall: Windows Settings - Apps, or uninstall.exe in the install folder.

Game voice / virtual microphone (BILIMUSIC)
------------------------------------------
BiliMusic can mix its own playback (optionally with your physical microphone)
and send the mix to a virtual microphone, so teammates in games / QQ / WeChat
calls can hear it. Everything is controlled inside BiliMusic:
  Sidebar -> "游戏内放歌" (Game voice).

Requirements:
  - The bundled virtual sound card is VB-CABLE from VB-Audio
    (www.vb-cable.com), a donationware product. The installer includes the
    official package unmodified under gamevoice\vbcable\ ; BiliMusic opens
    VB-Audio's official setup with administrator rights when you choose to
    install it. According to VB-Audio, a reboot is required after installing
    and after uninstalling the driver. BiliMusic itself never records game or
    system audio.
  - In your game / QQ / WeChat voice settings choose the virtual microphone
    named BILIMUSIC (VB-CABLE's recording endpoint, renamed from "CABLE Output"
    by BiliMusic's elevated helper; Windows shows it as
    "BILIMUSIC (VB-Audio Virtual Cable)" because it appends the interface name). The physical microphone stays
    available to other apps, and BiliMusic does not open it in music-only mode.
  - The virtual sound card is optional; without it normal playback is unchanged.
  - If you find the virtual microphone useful, please support VB-Audio:
    https://vb-audio.com/Cable/

Renaming / restoring the virtual microphone:
  Windows 11 shows the virtual microphone as "BILIMUSIC (VB-Audio Virtual Cable)".
  BiliMusic's elevated helper renames it through the protected endpoint property
  store: IMMDevice::OpenPropertyStore(STGM_READWRITE), setting
  PKEY_Device_DeviceDesc (the same field edited by Settings -> Sound -> device
  properties -> Rename) and Commit(). This requires administrator rights, which
  is why the app starts itself with UAC for the rename. A restart of the game /
  QQ / WeChat is enough for them to list the new name; Windows may need a few
  seconds to refresh the Sound settings display.
  To restore the original name, rename it in Windows Sound settings to
  "CABLE Output" (or run the VB-CABLE uninstaller, which removes the endpoint).

Uninstalling VB-CABLE:
  Run gamevoice\vbcable\VBCABLE_Setup_x64.exe as administrator and choose the
  uninstall option, then reboot. BiliMusic's own uninstaller does NOT remove
  the shared VB-CABLE driver automatically. Do not use third-party cleaners
  for "leftovers".
