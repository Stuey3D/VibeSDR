# Steer — the virtual-room tuner behind the Spatial Enhancer (12-24)

A macOS test app: seven virtual speakers + sub in a room, through the SADIE II KU100 HRIRs, with VibeUpmix51 feeding it.
Stuart dialled the "Generic room" in it; `STEER_SETTINGS=generic-room-settings.txt STEER_BAKE=out.json Steer` bakes the
app's VibeRoom filters + constants (VibePowerModule.swift `VibeRoom`).

Build: `swiftc -O -parse-as-library Steer.swift Upmix.swift -o Steer.app/Contents/MacOS/Steer` with `hrir.bin`
(mirror-symmetrised SADIE export, 18 MB — not in git; a copy is in ~/VibeSDR-steer) in Contents/Resources.
Batch renders: `STEER_SETTINGS=… STEER_IN=list.txt STEER_OUT=dir Steer` (never opens the audio device).
