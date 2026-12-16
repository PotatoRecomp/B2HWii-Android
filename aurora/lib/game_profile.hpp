#pragma once

// The game this aurora is built for: the only per-game values in aurora's sources, so the files that use
// them (recorder.cpp) are the same in every game's tree. Utage keeps its own copy of this file with
// io_github_dezer04_sb3utage.

// The app's Java package as JNI spells it in the names of the natives aurora defines itself.
#define AURORA_GAME_JNI_PACKAGE com_shiinobu_basara

// AURORA_GAME_JNI(GameRecorder, nativeStart) is Java_com_shiinobu_basara_GameRecorder_nativeStart. The
// extra level expands the package macro before ## pastes it.
#define AURORA_GAME_JNI_PASTE(pkg, cls, fn) Java_##pkg##_##cls##_##fn
#define AURORA_GAME_JNI_NAME(pkg, cls, fn) AURORA_GAME_JNI_PASTE(pkg, cls, fn)
#define AURORA_GAME_JNI(cls, fn) AURORA_GAME_JNI_NAME(AURORA_GAME_JNI_PACKAGE, cls, fn)
