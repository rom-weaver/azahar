# EmulatorJS core

These files build Azahar as an EmulatorJS core.

- `build-core.sh <release-dir>` builds the core, links it with the pinned EmulatorJS/RetroArch and writes the release files.
- `retroarch-azahar-link.patch` holds the changes to RetroArch's link step.
- `core.json` and `build.json` are packed into the core for EmulatorJS.

## Releases

`.github/workflows/emulatorjs-release.yml` runs the script and publishes the files:

- **Nightly:** every push to `emulatorjs-2127.1.1` publishes the prerelease `2127.1.1-nightly.<commit>`.
- **Numbered:** run "EmulatorJS core release" by hand in GitHub Actions. It publishes `2127.1.1-rw.<number>`.
  An empty number takes the next one.

`2127.1.1` is the Azahar release the branch is based on. The workflow reads it from the branch's history, so
merging a newer Azahar release changes it and restarts the numbers at 1.

Published files are never replaced, because rom-weaver pins their checksums.
