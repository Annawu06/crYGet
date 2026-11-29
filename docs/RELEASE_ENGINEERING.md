# Build and release verification

Ordinary branch pushes and PRs only build/test and upload artifacts. A tag such as
`v2026.11.28` invokes Release, which calls the same build workflow and publishes
only after both platforms pass. `v2026.11.28-rc.1` (also alpha/beta) is a
prerelease and cannot become Latest. Existing releases are not silently skipped
or overwritten. Failed publication can be investigated without replacing assets.

`scripts/version.sh` is the package version source: explicit CI version, exact
release tag, otherwise `0.0.0-dev.<commit>`. Debian converts the suffix to `~`
so a prerelease sorts below its final version, and adds `+debian.forky`.
Windows uses the version in package names and installed DisplayVersion.

## Windows baseline

Run 44532505359, job 135589228320 compiled and passed all three existing CTests.
It failed packaging because `bcryptprimitives.dll`, an operating-system DLL,
was incorrectly treated as an application DLL. The package scanner now excludes
that DLL, while still failing for unknown missing dependencies.

The recorded baseline was GCC 16.2.0-7, Node 26.13.1-3 and libuv 1.53.0-1.
`scripts/windows-ucrt64.lock` records the complete UCRT64 package transaction;
CI installs those exact archive filenames together, on windows-2025, with
NSIS 3.13.0. It does not silently upgrade if an archive disappears. Update the
lock as a set and verify both installer and portable launch before releasing.
The MSYS bootstrap and hosted OS image are still maintained by their providers;
this is dependency pinning, not a claim of bit-for-bit reproducibility.
`toolchain-windows.txt` captures GCC, CMake, Node/V8 versions and pacman packages.

## Linux baseline

Packages target Debian Forky x86-64. The package dependencies are determined by
`dpkg-shlibdeps`, not guessed from a distro name. CI installs the generated DEB
and runs `/usr/bin/cryget-desktop --self-test`. `toolchain-linux.txt` records the
actual compiler and package versions. Forky is rolling; this workflow does not
promise binary reproducibility or compatibility with Trixie/Ubuntu.

## Historical test release

`scripts/mark-windows-test-prerelease.sh` verifies that the known Windows release
contains a test installer before setting `prerelease=true` and `make_latest=false`.
It requires an authenticated `gh` with release write access and `jq`. It does not
modify assets. The legacy Windows stable release has no SHA256SUMS; README states
that explicitly. Every new release generates one manifest over the exact uploaded
packages and toolchain records.

## Validation before a stable tag

- CTest and the Windows installer/portable smoke tests must pass on the tag.
- Exercise a slow multi-page playlist, mixed video/list input, cancel followed by
  retry, and close during parsing. The window must remain interactive and a
  canceled batch must never enqueue, including a result already waiting for UI.
- Confirm destination and quality remain the initial snapshot while parsing.
- Check invalid input, network failure and empty/private list messages.
- Confirm the Release badge, names, support matrix and SHA256SUMS match downloads.
- Perform a real public-video download on both platforms; offline tests cannot
  establish current YouTube compatibility.
