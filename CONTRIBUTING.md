# Contributing to Overlook

Thank you for helping. Bug reports, ideas and pull requests are all welcome.

- **A bug or an idea:** [open an issue](https://github.com/wallbangz/Overlook/issues/new). A security problem goes to the private form instead: see [SECURITY.md](SECURITY.md).
- **A bigger change:** open an issue first, so we can agree on the approach.

## Build and test

1. Run `build.cmd` from a plain Command Prompt. What it needs is in the [README](README.md#build).
2. Run the self-tests. Each writes its results to the folder, and `ALL PASS` or an exit code of 0 means it passed:

   ```bat
   start /wait bin\Overlook.exe --ini-test C:\some\folder
   start /wait bin\Overlook.exe --update-test C:\some\folder
   start /wait bin\Overlook.exe --weather-test C:\some\folder
   ```

GitHub runs the same build and tests on every pull request, and there a compiler warning fails the build. [docs/DETAILS.md](docs/DETAILS.md) explains how each part behaves and what else can be tested.

## What a change should keep to

- **Light.** Overlook runs all day, so anything new has to be worth its CPU, graphics and memory cost.
- **No dependencies.** One exe, Windows' own libraries, nothing to install.
- **Private.** It contacts only Open-Meteo and GitHub, and sends nothing about the user beyond the city.
- **Old settings files keep working.** Keys in `Overlook.ini` never change their meaning.
- **Documented.** A change that users can see gets a line under `Unreleased` in [CHANGELOG.md](CHANGELOG.md), and DETAILS.md is updated with it.
