# Verification harness

Ad-hoc helpers used while checking the Win32 front end and the packaging.
They talk to a *running* application through the Win32 API, so they need the
exe to be built and, for the capture scripts, a real desktop session.

| script | what it does |
| --- | --- |
| `shot.py OUT.png [exe] [file]` | Starts the app, waits for the window, captures it DPI-aware (the process is per-monitor DPI aware, so a non-aware capture would come out at the wrong size). |
| `desc2.py IMG.png [cols] [x0 y0 x1 y1]` | Prints a crop as ASCII using the theme palette, for checking layout without an image viewer. Uses a 12-unit tolerance; white and the sidebar colour are close, so pass tolerance 2 for the background. |
| `bench.py EXE` | Times four fixed renders with `gqcli render`, best of three, and prints evaluations plus milliseconds. Used to compare the static and DLL builds. |
| `probe_shellicon.py` | Asks the shell (`SHGetFileInfoW`) which icon it would show for each exe, and reports the dominant colours, which is how a stale Explorer icon cache was told apart from a missing resource. |
| `probe_icon.py` | Loads the embedded icon resource straight out of the exe at several sizes and reads the version resource. |
| `chk_png.py FILE.png` | Prints size, mode and the dominant colours of a rendered PNG. |

Everything writes to the current directory or the system temp directory; none of
it touches the build tree.