# Development Guide

This guide provides instructions for building and deploying the project.

## 1. Prerequisites

- **Android Studio** (or Android SDK & NDK)
- **Gradle**
- **ADB** (Android Debug Bridge)

## 2. Build Instructions

### Native Code & APK

Before building, use a clean release build:

```powershell
chcp 65001 > $null
$env:JAVA_HOME="C:\Program Files\Android\Android Studio\jbr"
.\gradlew clean assembleRelease
```

For local debug-only work, use:
```powershell
chcp 65001 > $null
$env:JAVA_HOME="C:\Program Files\Android\Android Studio\jbr"
.\gradlew assembleDebug
```

The release APK will be located at: `app\build\outputs\apk\release\app-release.apk`

The debug APK will be located at: `app\build\outputs\apk\debug\app-debug.apk`

## 3. Branches and Releases

### Branch flow

- `main` is the release branch. Every push to `main` publishes a public release, so only release PRs merge into it.
- `dev` is the integration branch. Open fix and feature PRs against `dev`. Merging into `dev` does not build anything.
- To release, bump `versionCode` (+1) and `versionName` in `app/build.gradle` on `dev`, then open one `dev` → `main` PR. List every issue it ships in the PR body (`Closes #N`); GitHub only auto-closes issues when a PR merges into `main`.

### GitHub Actions `Build APK` workflow

The workflow runs on:

- a push to `main` (ignoring changes to `*.md` and `docs/`)
- a `data-release` dispatch from the translation data repository
- a daily schedule
- a manual run from the GitHub Actions tab

Each run:

- Picks the latest `Project-Hoshimi/ipr-translation-data-en` release (or the tag from the dispatch).
- Builds the full and lite release APKs.
- Publishes them as release `{versionName}-data.{dataTag}` and marks it Latest. If that release already exists, it replaces the APKs.
- Deletes all but the newest 7 data releases.

Scheduled and dispatched runs skip when the release already exists. Pushes and manual runs always build.

## 4. Deployment & ADB Commands

### Install APK

```powershell
chcp 65001 > $null
.\platform-tools\adb.exe -s 127.0.0.1:16384 install -r "app\build\outputs\apk\release\app-release.apk"
```
or
```powershell
chcp 65001 > $null
.\platform-tools\adb.exe -s emulator-5556 install -r "app\build\outputs\apk\release\app-release.apk"
```

## Repository layout

This repository contains the Android implementation. iOS is maintained separately at `../hoshimi-localify-ios`. Use UTF-8 for PowerShell and text files. Do not modify the sibling iOS repository unless requested.
