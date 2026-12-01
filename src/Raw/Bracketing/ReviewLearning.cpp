#include "ReviewEvidence.h"
#include <windows.h>
#include <shlobj.h>
#include <fstream>


namespace Raw::Bracketing {
namespace {
struct ExamplesFile {
    std::filesystem::path path;
    HANDLE lock = INVALID_HANDLE_VALUE;
    ExamplesFile(bool writing) {
        PWSTR root = nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &root)))
            return;
        path = std::filesystem::path(root) / L"Stack" / L"Burst" / L"ReviewExamples.json";
        CoTaskMemFree(root);
        if (!writing)
            return;
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec)
            return;
        lock = CreateFileW((path.wstring() + L".lock").c_str(), GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        OVERLAPPED range{};
        if (lock != INVALID_HANDLE_VALUE && !LockFileEx(lock, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &range)) {
            CloseHandle(lock);
            lock = INVALID_HANDLE_VALUE;
        }
    }
    ~ExamplesFile() {
        if (lock != INVALID_HANDLE_VALUE)
            CloseHandle(lock);
    }
    nlohmann::json Read() const {
        const auto file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return nlohmann::json::array();
        LARGE_INTEGER size{};
        std::string bytes;
        if (GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= 256 * 1024) {
            bytes.resize(static_cast<std::size_t>(size.QuadPart));
            DWORD count = 0;
            if (!ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) || count != bytes.size())
                bytes.clear();
        }
        CloseHandle(file);
        auto records = nlohmann::json::parse(bytes, nullptr, false);
        return records.is_array() && records.size() <= 96 ? records : nlohmann::json::array();
    }
};
} // namespace
void ReadReviewSuggestions(BurstReview& report, const std::string& set) {
    const auto records = ExamplesFile(false).Read();
    for (auto& cell : report.cells) {
        if (cell.confidence < .5f)
            continue;
        float best = .65f;
        for (const auto& r : records) {
            if (!r.is_object() || !r.contains("set") || !r["set"].is_string() || r["set"] == set ||
                !r.contains("action") || !r["action"].is_number_integer() || !r.contains("signature"))
                continue;
            const int action = r["action"];
            const auto& sig = r["signature"];
            if (action < 0 || action > 3 || action == int(ReviewAction::IgnoreFrame) || !sig.is_array() ||
                sig.size() != 3 || !std::all_of(sig.begin(), sig.end(), [](const auto& v) { return v.is_number(); }))
                continue;
            const float score = ReviewSimilarity(sig.get<std::array<float, 3>>(), cell.signature);
            if (score >= best && score > .65f) {
                cell.suggested = action;
                best = score;
            }
        }
    }
}
bool RememberReviewExamples(const BracketingRecipe& recipe, const std::string& set) {
    if (std::none_of(recipe.reviewMarks.begin(), recipe.reviewMarks.end(),
                     [](const auto& m) { return m.remember && m.action != ReviewAction::IgnoreFrame; }))
        return true;
    ExamplesFile file(true);
    if (file.lock == INVALID_HANDLE_VALUE)
        return false;
    auto records = file.Read();
    bool changed = false;
    for (const auto& m : recipe.reviewMarks) {
        if (!m.remember || m.action == ReviewAction::IgnoreFrame)
            continue;
        nlohmann::json r = {{"set", set}, {"signature", m.signature}, {"action", int(m.action)}};
        const auto previous = std::find_if(records.begin(), records.end(), [&](const auto& record) {
            return record.is_object() && record.contains("set") && record.at("set") == set &&
                   record.contains("signature") && record.at("signature") == r.at("signature");
        });
        if (previous != records.end()) {
            if (*previous == r)
                continue;
            records.erase(previous);
        }
        if (records.size() >= 96)
            records.erase(records.begin());
        records.push_back(std::move(r));
        changed = true;
    }
    if (!changed)
        return true;
    auto temp = file.path;
    temp += L".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << records.dump();
        out.close();
        if (!out)
            return false;
    }
    return MoveFileExW(temp.c_str(), file.path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}
} // namespace Raw::Bracketing
