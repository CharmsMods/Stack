#pragma once
#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <string>
#include <vector>
namespace Stack::Editor::RawLabInternal {
inline const std::vector<std::wstring>& BrowserImageExtensions(bool capturesOnly = false) {
    static const std::vector<std::wstring> captures={L".3fr",L".arw",L".cr2",L".cr3",L".dng",L".fff",L".iiq",
        L".nef",L".nrw",L".orf",L".pef",L".raf",L".raw",L".rw2",L".rwl",L".sr2",L".srf"};
    static const auto types=[] {
        std::vector<std::wstring> all={L".jpg",L".jpeg",L".png",L".bmp",L".tga",L".tif",L".tiff",L".webp",L".avif",L".heic"};
        all.insert(all.end(), captures.begin(), captures.end());
        return all;
    }();
    return capturesOnly ? captures : types;
}
inline bool BrowserImagePath(const std::filesystem::path& path, bool capturesOnly = false) {
    auto ext=path.extension().wstring();std::transform(ext.begin(),ext.end(),ext.begin(),::towlower);
    const auto& types=BrowserImageExtensions(capturesOnly);return std::find(types.begin(),types.end(),ext)!=types.end();
}
}
