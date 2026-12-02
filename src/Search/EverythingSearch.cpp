#include "FolderIndexInternal.h"

#include <algorithm>
#include <cstring>
#include <string_view>

namespace Stack::Search::Detail {
namespace {
// Unicode query/reply layout published in voidtools' Everything IPC SDK.
// These are 32-bit offsets, including the reply window handle, on both architectures.
struct QueryHeader { DWORD window, message, flags, offset, limit; };
struct ResultHeader { DWORD totalFolders, totalFiles, total, folders, files, count, offset; };
struct ResultItem { DWORD flags, nameOffset, parentOffset; };
constexpr DWORD ResultLimit = 256;
constexpr DWORD ReplyMessage = 0x53544B45;
constexpr wchar_t WindowClass[] = L"Stack.EverythingFolderSearch";

struct Reply {
    std::vector<FolderIndex::Result::Item> items;
    bool complete = false;
};

std::wstring_view ReadText(const BYTE* bytes, size_t size, DWORD offset, size_t start) {
    if (offset < start || offset % sizeof(wchar_t) || offset >= size) return {};
    const auto* string = reinterpret_cast<const wchar_t*>(bytes + offset);
    const auto available = (size - offset) / sizeof(wchar_t);
    const auto* end = std::find(string, string + std::min<size_t>(32768, available), L'\0');
    if (end == string + std::min<size_t>(32768, available)) return {};
    return {string, static_cast<size_t>(end - string)};
}

LRESULT CALLBACK Receive(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(l);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    if (message != WM_COPYDATA) return DefWindowProcW(window, message, w, l);
    auto* reply = reinterpret_cast<Reply*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    const auto* packet = reinterpret_cast<const COPYDATASTRUCT*>(l);
    if (!reply || reply->complete || !packet || packet->dwData != ReplyMessage ||
        !packet->lpData || packet->cbData < sizeof(ResultHeader) || packet->cbData > (8u << 20)) return FALSE;
    ResultHeader header;
    const auto* bytes = static_cast<const BYTE*>(packet->lpData);
    std::memcpy(&header, bytes, sizeof(header));
    if (header.count > ResultLimit || header.offset) return FALSE;
    const size_t start = sizeof(header) + header.count * sizeof(ResultItem);
    if (start > packet->cbData) return FALSE;
    try {
        for (DWORD i = 0; i < header.count; ++i) {
            ResultItem item;
            std::memcpy(&item, bytes + sizeof(header) + i * sizeof(item), sizeof(item));
            const auto name = ReadText(bytes, packet->cbData, item.nameOffset, start);
            const auto parent = ReadText(bytes, packet->cbData, item.parentOffset, start);
            if (name.empty() || parent.empty() || name == L"." || name == L".." ||
                name.find_first_of(L"\\/:") != name.npos) continue;
            auto path = std::filesystem::path(parent) / name;
            if (path.is_absolute()) reply->items.push_back({std::move(path), (item.flags & 1) != 0});
        }
    } catch (...) { reply->items.clear(); }
    reply->complete = true;
    return TRUE;
}

bool RegisterReceiver() {
    WNDCLASSW cls{};
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = WindowClass;
    cls.lpfnWndProc = Receive;
    return RegisterClassW(&cls) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}
}

void PreviewIndexedNames(FolderIndex::Result& result, const std::wstring& scopeKey,
                         const std::wstring& cacheKey, const std::wstring& name,
                         const std::vector<std::wstring>& extensions, bool directories,
                         const std::function<bool()>& current) {
    // Called only on the query worker while its own folder catalog is cold.
    // Leave query-language operators and fuzzy names to the authoritative catalog.
    const auto server = FindWindowW(L"EVERYTHING_TASKBAR_NOTIFICATION", nullptr);
    if (!server || scopeKey.empty() || name.find_first_of(L"\"<>|:*?\\/") != name.npos) return;
    static const bool registered = RegisterReceiver();
    if (!registered) return;
    std::wstring query = L"\"" + scopeKey;
    if (query.back() != L'\\') query += L'\\';
    query += L"\" \"" + name + L"\"";
    if (directories) query += L" folder:";
    else if (!extensions.empty()) {
        query += L" <folder:|ext:";
        for (const auto& extension : extensions) {
            if (extension.size() < 2 || extension[0] != L'.' ||
                extension.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz0123456789", 1) != extension.npos) return;
            query += extension.substr(1) + L";";
        }
        query.back() = L'>';
    }
    Reply reply;
    struct Window {
        HWND handle;
        ~Window() { if (handle) DestroyWindow(handle); }
    } receiver{CreateWindowExW(0, WindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                               GetModuleHandleW(nullptr), &reply)};
    if (!receiver.handle) return;
    const QueryHeader header{HandleToUlong(receiver.handle), ReplyMessage, 0, 0, ResultLimit};
    std::vector<BYTE> bytes(sizeof(header) + (query.size() + 1) * sizeof(wchar_t));
    std::memcpy(bytes.data(), &header, sizeof(header));
    std::memcpy(bytes.data() + sizeof(header), query.c_str(), bytes.size() - sizeof(header));
    COPYDATASTRUCT packet{2, static_cast<DWORD>(bytes.size()), bytes.data()};
    DWORD_PTR accepted = 0;
    const auto until = GetTickCount64() + 160;
    if (!SendMessageTimeoutW(server, WM_COPYDATA, reinterpret_cast<WPARAM>(receiver.handle),
        reinterpret_cast<LPARAM>(&packet), SMTO_ABORTIFHUNG, 64, &accepted) || !accepted) return;
    while (!reply.complete && current() && GetTickCount64() < until) {
        MsgWaitForMultipleObjectsEx(0, nullptr, 12, QS_SENDMESSAGE, MWMO_INPUTAVAILABLE);
        MSG message;
        PeekMessageW(&message, receiver.handle, 0, 0, PM_NOREMOVE); // dispatch sent WM_COPYDATA
    }
    if (!reply.complete || !current()) return;
    for (auto& item : reply.items) {
        const auto path = PathKey(item.path);
        if (!Within(path, scopeKey) || path == scopeKey || Within(path, cacheKey)) continue;
        if (Fold(item.path.filename().wstring()).find(name) == std::wstring::npos) continue;
        if (!item.directory && (directories || (!extensions.empty() &&
            std::find(extensions.begin(), extensions.end(), Fold(item.path.extension().wstring())) == extensions.end()))) continue;
        result.items.push_back(std::move(item));
    }
}
}
