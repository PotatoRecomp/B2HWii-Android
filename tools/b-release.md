# Releasing B2H Android (stable, with auto update)

Players get updates from the app's updater (`Updater.java`), which reads
`https://api.github.com/repos/PotatoRecomp/B2HWii-Android/releases/latest`. Only stable releases go there;
test builds (`1.2.1-opt-pgoNN`) stay manual installs.

## Signing key: use this one, and no other

From 2.0 on, releases are signed with the project's own release key (DeZer04, agreed with the original developer):

- Owner `CN=DeZer04, OU=SBH2HEROES-INDO, O=DeZer04, C=ID`, RSA 4096, valid until 2126
- SHA-256 `11:95:0A:29:E5:FD:FB:5E:19:A2:AC:8A:10:69:3F:22:9D:27:07:38:96:62:8B:94:45:10:D6:F0:8E:EE:63:7F`
- SHA-1 `1E:46:76:19:54:B9:51:12:DA:59:A6:D4:82:EC:D6:F9:16:A6:55:54`

Every later release must carry this certificate, or Android refuses to install it over a player's app and the updater
fails. Keep the keystore and its passwords out of the repository and backed up; losing them means players must
uninstall again. Releases 1.0 to 1.2.1-hotfix were signed with a different key (SHA-256 `B6:6B:E8:26:…:FD:29`, an
Android debug certificate), which is why 2.0 cannot install over them.

Sign the unsigned APK (`-PbasaraUnsigned`) with build-tools, then verify:

```
apksigner sign --ks <release keystore> --ks-key-alias sbh2 --ks-pass env:KSP --key-pass env:KP --out <signed>.apk <unsigned>.apk
apksigner verify --print-certs <signed>.apk                # SHA-256 must be 11:95:0A:29…63:7F
```

(`KSP`/`KP` set from the keystore's properties for that command only; never print or commit them.)

### Asset name

The updater installs the asset whose name ends in `-android-arm64.apk`. **2.0 only** is attached as
`basara2heroes-2.0-arm64.apk`, without that ending, so 1.x apps (old key) do not download it and fail to install;
their players follow the release notes instead. 2.0.1 (a hotfix) is attached the same way, as
`basara2heroes-2.0.1-arm64.apk`. After the move from 1.x, use `basara2heroes-X.Y.Z-android-arm64.apk` again.

1.x and 2.0 have the same updater, so a 1.x app still installed will download such a release and fail to install
it (different key) with a toast. Keep the "Moving from 1.x" notice at the top of those release notes while 1.x is
around, and never add `basara-min-version` then: it would make that failing update required for 1.x.

## Build

- Online updates on: package **without** `-PbasaraOfflineUpdates` (the test packaging passes it).
- `-PbasaraVersionName=<X.Y.Z>`, exactly the tag without the `v` (2.0: `2.0`, versionCode 200) (`Updater.isNewer` compares the tag with the
  installed versionName).
- `-PbasaraVersionCode=<N>` above every earlier release (the test builds use 1000; a release must be higher than
  anything a player may have installed from a release).
- Native: a PGO + ThinLTO build of the release commit on a current profile.

## Publish (only when the owner says "rilis")

- Push the release commit as the branch `release-X.Y.Z` (as release-1.0 … release-1.2.1) and fast-forward `main` to it.
- GitHub release on `PotatoRecomp/B2HWii-Android`, tag `vX.Y.Z` on that commit, not a pre-release.
- Attach the APK as `basara2heroes-X.Y.Z-android-arm64.apk` (the updater takes the asset ending in
  `-android-arm64.apk` and checks GitHub's SHA-256 digest of it).
- Optional: `<!-- basara-min-version: X.Y.Z -->` in the release body makes older versions update first.

## Testers

Test builds are signed with the build PC's debug key, so a phone with a test build must uninstall it before
installing a release (the game's own data in `Basara2Heroes/` stays; app settings are lost).
