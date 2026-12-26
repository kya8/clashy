# Quirks and workarounds

## macOS popup menu tracking bug

As of macOS 27.3, dismissing a dropdown can leave AppKit tracking mouse
movement even after the window closes. If Clashy's CPU usage rises as
you move the pointer, relaunch Clashy.

[AppDelegate](../macos/Clashy/App/ClashyApp.swift) ignores late mouse
entry events for hidden popup menus. To check whether the workaround
is still needed, disable the event monitor in a local build, change
**Logs → Level** a few times, then close the window. Compare CPU usage
in Activity Monitor with the pointer moving and stationary.
