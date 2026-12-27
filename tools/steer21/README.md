Steer 2.1 (2026-12-27): stereo → two virtual speakers + straight-through sub + a hint of room. One file, no upmix.
Build: swiftc -O -wmo -parse-as-library Steer21.swift -o "Steer 2.1.app/Contents/MacOS/Steer21" (hrir.bin + hrir-kemar.bin in Resources, as Steer).
Tests: S21_IN=a.wav:b.wav S21_OUT=dir S21_CFG="crossover 110" (S21_ORIG=1 = the original through the same path); S21_PLAY=file = silent self-test.
