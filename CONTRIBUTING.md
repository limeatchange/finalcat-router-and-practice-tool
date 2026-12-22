# Contributing

Run `./build.sh` before you open a pull request. It runs the tests and must finish without errors.

- Nothing called from `IOProc` in `FCEngine.m` may allocate memory, take a lock, or call Objective-C or Swift.
- The signal processing in `fc_*.c` is plain C, so its tests also run on Linux: `cc Tests/meter_test.c Sources/Engine/fc_meter.c -lm && ./a.out`.
- Every text on screen needs a Hungarian and an English version: `model.t("magyar", "English")`.
- To see the layout without audio devices, run the app with `--snapshot <folder>`; it writes each window as a PNG in both languages.
