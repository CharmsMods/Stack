#include "WindowExports.h"
#include "Protocol.h"
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

namespace Stack::BurstEngine {
namespace {
struct ShellApartment {
    HRESULT status = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~ShellApartment() { if (SUCCEEDED(status)) CoUninitialize(); }
};
}
std::filesystem::path PickBurstFile(HWND window,BurstFileDialog kind) {
    ShellApartment apartment;
    const bool save=kind==BurstFileDialog::SavePreset;
    const bool folder=kind==BurstFileDialog::ExportFolder;
    const bool project=kind==BurstFileDialog::OpenProject;
    Microsoft::WRL::ComPtr<IFileDialog> dialog;
    if(FAILED(CoCreateInstance(save?CLSID_FileSaveDialog:CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&dialog)))) throw std::runtime_error("Windows could not open the file picker.");
    FILEOPENDIALOGOPTIONS options{};
    if(SUCCEEDED(dialog->GetOptions(&options))) dialog->SetOptions(options | FOS_FORCEFILESYSTEM |
        FOS_NOCHANGEDIR | (folder?FOS_PICKFOLDERS:save?FOS_OVERWRITEPROMPT:FOS_FILEMUSTEXIST));
    if(!folder) {
        const COMDLG_FILTERSPEC filter{project?L"Burst projects":L"Burst look presets",
            project?L"*.burstproject":L"*.burstlook"};
        dialog->SetFileTypes(1,&filter);
        if(save) dialog->SetDefaultExtension(L"burstlook");
    }
    dialog->SetTitle(folder?L"Choose an export folder":project?L"Open Burst project":
                       save?L"Save look preset":L"Load look preset");
    const HRESULT hr=dialog->Show(window);
    if(hr==HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
    Microsoft::WRL::ComPtr<IShellItem> item;
    PWSTR text=nullptr;
    if(FAILED(hr) || FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&text)))
        throw std::runtime_error("Windows could not read the selected path.");
    std::filesystem::path path(text);
    CoTaskMemFree(text);
    return path;
}

std::string RevealExport(const std::filesystem::path& path) {
    ShellApartment apartment;
    PIDLIST_ABSOLUTE item = ILCreateFromPathW(path.c_str());
    if (!item) return "Windows could not find the exported file.";
    PIDLIST_ABSOLUTE parent = ILCloneFull(item);
    HRESULT hr = E_FAIL;
    if (parent && ILRemoveLastID(parent)) {
        PCUITEMID_CHILD child = ILFindLastID(item);
        hr = SHOpenFolderAndSelectItems(parent, 1, &child, 0);
    }
    ILFree(parent);
    ILFree(item);
    return SUCCEEDED(hr) ? "" : "Windows could not show the file in Explorer.";
}

std::string OpenExportsWith(HWND window, const std::vector<std::filesystem::path>& paths) {
    if (paths.empty()) return "Select one or more exported files.";
    ShellApartment apartment;
    Microsoft::WRL::ComPtr<IFileOpenDialog> picker;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&picker))))
        return "Windows could not open the application picker.";
    const COMDLG_FILTERSPEC filters[]{{L"Windows applications", L"*.exe"}};
    picker->SetFileTypes(1, filters);
    picker->SetTitle(L"Choose an application for the exported images");
    const auto chosen=picker->Show(window);
    if (chosen==HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
    Microsoft::WRL::ComPtr<IShellItem> item;
    PWSTR filename = nullptr;
    if (FAILED(chosen) || FAILED(picker->GetResult(&item)) ||
        FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&filename)))
        return "Windows could not read the chosen application.";
    std::filesystem::path application(filename);
    CoTaskMemFree(filename);
    // Windows filesystem names exclude quotes and these are file arguments
    // (never trailing backslashes). Supply the binary separately from argv.
    const std::wstring prefix=L"\""+application.wstring()+L"\"";
    std::size_t next=0;
    while (next<paths.size()) {
        auto command=prefix;
        const auto first=next;
        while (next<paths.size()) {
            const auto& path=paths[next].native();
            if (command.size()+path.size()+4>32767) break;
            command+=L" \"";command+=path;command+=L'"';++next;
        }
        if (next==first) return "An export path exceeds the Windows command-line length limit.";
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(application.c_str(),command.data(),nullptr,nullptr,FALSE,0,nullptr,
                            nullptr,&startup,&process))
            return WindowsError("Open exported images");
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    return {};
}
}
