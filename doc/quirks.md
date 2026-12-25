# Quirks and workarounds

## Background CPU usage after dismissing a dropdown

As of macOS 27.3, AppKit can keep tracking mouse movement after a dropdown menu
closes. Moving the pointer anywhere on screen then raises CPU usage in
Clashy's main process, even with all windows closed. Switching pages
doesn't clear the tracking request. Relaunching Clashy does.

We reproduced this with a standalone AppKit `NSPopUpButton`. A temporary
menu effect window (`_NSGlassEffectWindow`) can receive a `mouseEntered`
event after AppKit hides it. The window requests background mouse movement
and can disappear without releasing that request, leaving tracking enabled
for the whole process.

[`AppDelegate`](../macos/Clashy/App/ClashyApp.swift) installs a local event
monitor that drops `mouseEntered` only for hidden windows at the
`.popUpMenu` level. It passes through events for visible menus and all
`mouseExited` events so AppKit can end existing tracking.

To check whether Apple has fixed the issue, run a build without the monitor.
Use the mouse to change **Level** in **Logs** or **Routing mode** in **Clash**
several times. Close the window with Clashy still running in the menu bar. In
Activity Monitor, compare Clashy's CPU usage while moving the pointer and while
holding it still. Repeat the check because the timing of the late event varies.
