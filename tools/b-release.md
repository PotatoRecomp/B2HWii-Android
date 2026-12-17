# Releasing B2H Android (stable, with auto update)

Players get updates from the app's updater (`Updater.java`), which reads
`https://api.github.com/repos/PotatoRecomp/B2HWii-Android/releases/latest`. Only stable releases go there;
test builds (`1.2.1-opt-pgoNN`) stay manual installs.

## Signing key: use this one, and no other

The APK of a release **must** be signed with the certificate the official releases already use, or Android refuses
to install it over a player's app (signature mismatch) and the updater fails:

- SHA-256: `B6:6B:E8:26:4C:A5:60:E9:92:30:21:58:0E:78:71:62:3C:34:6F:94:2E:B7:A1:E6:58:36:0E:B2:22:7B:FD:29`
- SHA-1: `D7:C6:E4:03:0B:AF:E4:22:C4:78:12:28:B6:8C:40:0A:94:18:8E:A0`

`v1.2.1-hotfix` (basara2heroes-1.2.1-hotfix-android-arm64.apk) carries it; `apksigner` shows it as an Android
debug certificate (`CN=Android Debug, O=Android, C=US`), i.e. the debug keystore of the machine that built the
official releases. The repo holds no keystore and no signing config (`app/build.gradle` signs release builds with
`signingConfigs.debug`), so the keystore has to come from the owner. Never commit it, and never write its passwords
into a file.

Before signing, check the keystore you were given:

```
keytool -list -v -keystore <keystore> -alias <alias>      # asks for the password
```

Its SHA-256 must equal the one above. Keystores on the build PC (2026-12-17) whose fingerprints have not been checked
(PKCS12; they need their passwords): `F:\basara_work\app\keystore\sbh2-release.jks` (alias `sbh2`),
`F:\basara_work\apk_work\keys\basara2id-release.jks` (alias `basara2id`). The test builds' key (this PC's
`~/.android/debug.keystore`, SHA-256 `C0:BE:BD:10:…:25`) is not the release key.

After building, verify the APK itself:

```
apksigner verify --print-certs <apk>                      # build-tools; SHA-256 must be B6:6B:E8:26…
```

## Build

- Online updates on: package **without** `-PbasaraOfflineUpdates` (the test packaging passes it).
- `-PbasaraVersionName=<X.Y.Z>`, exactly the tag without the `v` (`Updater.isNewer` compares the tag with the
  installed versionName).
- `-PbasaraVersionCode=<N>` above every earlier release (the test builds use 1000; a release must be higher than
  anything a player may have installed from a release).
- Native: a PGO + ThinLTO build of the release commit on a current profile.

## Publish (only when the owner says "rilis")

- GitHub release on `PotatoRecomp/B2HWii-Android`, tag `vX.Y.Z`, not a pre-release.
- Attach the APK as `basara2heroes-X.Y.Z-android-arm64.apk` (the updater takes the asset ending in
  `-android-arm64.apk` and checks GitHub's SHA-256 digest of it).
- Optional: `<!-- basara-min-version: X.Y.Z -->` in the release body makes older versions update first.

## Testers

Test builds are signed with the build PC's debug key, so a phone with a test build must uninstall it before
installing a release (the game's own data in `Basara2Heroes/` stays; app settings are lost).
