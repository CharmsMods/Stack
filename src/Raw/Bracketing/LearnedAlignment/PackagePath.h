#pragma once
#include <filesystem>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <shlobj.h>
#endif

namespace Raw::Bracketing::LearnedAlignment {
inline std::filesystem::path UserModelDirectory() {
#ifdef _WIN32
    PWSTR folder = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DONT_VERIFY, nullptr, &folder))) {
        std::filesystem::path root(folder);
        CoTaskMemFree(folder);
        return root / L"Stack Burst" / L"Models" / L"SeaRaft";
    }
#endif
    return {};
}
}
