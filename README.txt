Simple quick multiple custom DNS switch desktop widget for windows with basic customizations (made with claude code),
i need constant DNS changing because of my isp, tried some free apps and they did not serve me well and i don't want to pay for a simple task. so i made one with a prompt on claude code. 
no expert in this, use at your own risk.


DNS Switcher Widget (Win32)
===========================
Run DnsWidget.exe (it asks for admin rights, which netsh needs to change DNS).

- Click a preset to apply it to all active network adapters. "Automatic (DHCP)" restores router DNS.
- Drag the header to move. Mouse wheel scrolls the list. Right-click for menu.
- Gear icon: "Desktop only" mode (widget stays on the desktop, never over other windows), opacity, width/height, background/text/accent colors, font, always-on-top,
  start with Windows, and add/edit/remove/reorder DNS presets (IPv4 or IPv6).
- Settings are saved in %APPDATA%\DnsWidget\config.ini
- Autostart uses an elevated Task Scheduler task (DnsWidgetAutostart), so no UAC prompt at logon.
  Moving the exe? Untick and re-tick "Start with Windows".

Rebuild: build_mingw.bat (MinGW-w64) or build_msvc.bat (VS x64 Native Tools prompt).
