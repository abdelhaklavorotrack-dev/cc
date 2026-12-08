#pragma once

#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commdlg.h>
#include <shobjidl.h>
#include <shellapi.h>
#elif defined(__APPLE__)
#include <cstdio>
#endif

namespace nova::craft {

inline bool g_os_dialog_completed = false;
struct OsDialogScope {
    ~OsDialogScope() noexcept { g_os_dialog_completed = true; }
};

#ifdef __APPLE__
inline std::vector<std::filesystem::path> macos_osascript_pick(const char* script) {
    std::vector<std::filesystem::path> out;
    FILE* pipe = popen(script, "r");
    if (!pipe) return out;
    char line[4096];
    while (std::fgets(line, sizeof(line), pipe)) {
        std::string s(line);
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
        if (!s.empty()) out.emplace_back(std::move(s));
    }
    pclose(pipe);
    return out;
}
#endif

// Native OS file picker for importing one or multiple .glb / .gltf 3D models.
inline std::vector<std::filesystem::path> open_model_files_dialog() {
    std::vector<std::filesystem::path> out;
#ifdef _WIN32
    std::vector<wchar_t> buf(32768, L'\0');
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = L"3D Models (*.glb;*.gltf;*.fbx;*.obj)\0*.glb;*.gltf;*.fbx;*.obj\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = static_cast<DWORD>(buf.size());
    ofn.lpstrTitle = L"NOVA Studio — Import 3D Model (.glb / .gltf / .fbx / .obj)";
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        const wchar_t* p = buf.data();
        std::filesystem::path first(p);
        p += wcslen(p) + 1;
        if (*p == L'\0') {
            out.push_back(std::move(first));
        } else {
            while (*p != L'\0') {
                out.push_back(first / std::filesystem::path(p));
                p += wcslen(p) + 1;
            }
        }
    }
#elif defined(__APPLE__)
    out = macos_osascript_pick(
        "osascript -e 'POSIX path of (choose file with prompt \"NOVA Studio - Import 3D Model (.glb / .gltf)\" of type {\"glb\",\"gltf\",\"fbx\",\"obj\"})' 2>/dev/null");
#endif
    return out;
}

// Universal asset picker for NOVA Studio 1.0 Content Browser [Import] button
inline std::vector<std::filesystem::path> open_any_assets_dialog() {
    std::vector<std::filesystem::path> out;
#ifdef _WIN32
    std::vector<wchar_t> buf(32768, L'\0');
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = L"All Assets (*.glb;*.gltf;*.fbx;*.obj;*.hdr;*.exr;*.pfm;*.rgbe;*.dds;*.png;*.jpg;*.jpeg;*.tga;*.bmp;*.wav;*.ogg;*.nova.json)\0"
                      L"*.glb;*.gltf;*.fbx;*.obj;*.hdr;*.exr;*.pfm;*.rgbe;*.pic;*.dds;*.png;*.jpg;*.jpeg;*.tga;*.bmp;*.wav;*.ogg;*.nova.json\0"
                      L"3D Models (*.glb;*.gltf;*.fbx;*.obj)\0*.glb;*.gltf;*.fbx;*.obj\0"
                      L"HDRI / EXR Environments (*.hdr;*.exr;*.pfm;*.rgbe;*.pic;*.dds)\0*.hdr;*.exr;*.pfm;*.rgbe;*.pic;*.dds\0"
                      L"Textures (*.png;*.jpg;*.jpeg;*.tga;*.bmp)\0*.png;*.jpg;*.jpeg;*.tga;*.bmp\0"
                      L"Audio (*.wav;*.ogg)\0*.wav;*.ogg\0"
                      L"All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = static_cast<DWORD>(buf.size());
    ofn.lpstrTitle = L"NOVA Studio 1.0 — Import Assets";
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        const wchar_t* p = buf.data();
        std::filesystem::path first(p);
        p += wcslen(p) + 1;
        if (*p == L'\0') {
            out.push_back(std::move(first));
        } else {
            while (*p != L'\0') {
                out.push_back(first / std::filesystem::path(p));
                p += wcslen(p) + 1;
            }
        }
    }
#endif
    return out;
}

// Texture maps for the Material Studio (multi-select: albedo + normal + roughness ... in one go).
inline std::vector<std::filesystem::path> open_texture_files_dialog() {
    std::vector<std::filesystem::path> out;
#ifdef _WIN32
    std::vector<wchar_t> buf(32768, L'\0');
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = L"Texture Maps (*.png;*.jpg;*.jpeg;*.tga;*.bmp)\0*.png;*.jpg;*.jpeg;*.tga;*.bmp\0"
                      L"All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = static_cast<DWORD>(buf.size());
    ofn.lpstrTitle = L"NOVA Material Studio — Load Texture Maps (select several: Albedo, Normal, Roughness, Metallic, AO)";
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        const wchar_t* p = buf.data();
        std::filesystem::path first(p);
        p += wcslen(p) + 1;
        if (*p == L'\0') {
            out.push_back(std::move(first));
        } else {
            while (*p != L'\0') {
                out.push_back(first / std::filesystem::path(p));
                p += wcslen(p) + 1;
            }
        }
    }
#endif
    return out;
}

// Universal 360-degree HDRI / OpenEXR / PFM / DDS / Panorama picker
inline std::filesystem::path open_hdri_file_dialog() {
#ifdef _WIN32
    wchar_t buf[4096]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = L"HDRI & EXR Environments (*.hdr;*.hdri;*.exr;*.pfm;*.rgbe;*.pic;*.dds;*.png;*.jpg;*.jpeg;*.tga;*.bmp)\0"
                      L"*.hdr;*.hdri;*.exr;*.pfm;*.rgbe;*.pic;*.dds;*.png;*.jpg;*.jpeg;*.tga;*.bmp\0"
                      L"High Dynamic Range (*.hdr;*.hdri;*.exr;*.pfm;*.rgbe;*.pic;*.dds)\0*.hdr;*.hdri;*.exr;*.pfm;*.rgbe;*.pic;*.dds\0"
                      L"360 Panoramas (*.png;*.jpg;*.jpeg;*.tga;*.bmp)\0*.png;*.jpg;*.jpeg;*.tga;*.bmp\0"
                      L"All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
    ofn.lpstrTitle = L"NOVA Studio — Import 360 HDRI / EXR Environment";
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        return std::filesystem::path(buf);
    }
#endif
    return {};
}

// Select any file inside a SkinTokens GGUF bundle; RigForge uses its parent folder.
inline std::filesystem::path open_skintokens_bundle_file_dialog() {
#ifdef _WIN32
    wchar_t buf[4096]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = L"GGUF Model Weights (*.gguf)\0*.gguf\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
    ofn.lpstrTitle = L"Select a SkinTokens GGUF model file";
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) return std::filesystem::path(buf);
#endif
    return {};
}

inline std::filesystem::path open_project_file_dialog() {
#ifdef _WIN32
    wchar_t buf[4096]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = L"NOVA Project (*.nova-project.json)\0*.nova-project.json\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
    ofn.lpstrTitle = L"Open NOVA Project";
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        return std::filesystem::path(buf);
    }
#endif
    return {};
}

inline std::filesystem::path save_project_file_dialog() {
#ifdef _WIN32
    wchar_t buf[4096] = L"MyProject.nova-project.json";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = L"NOVA Project (*.nova-project.json)\0*.nova-project.json\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
    ofn.lpstrTitle = L"Create NOVA Project File";
    ofn.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    if (GetSaveFileNameW(&ofn)) {
        std::filesystem::path result(buf);
        const std::wstring name = result.filename().wstring();
        if (name.size() < 18 || name.substr(name.size() - 18) != L".nova-project.json") {
            result += L".nova-project.json";
        }
        return result;
    }
#endif
    return {};
}

inline std::filesystem::path open_scene_file_dialog() {
    OsDialogScope scope{};
#ifdef _WIN32
    wchar_t buf[4096]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = L"NOVA Scene (*.nscene;*.nova.json)\0*.nscene;*.nova.json;*.json\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
    ofn.lpstrTitle = L"NOVA PRISM — Open Scene";
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        return std::filesystem::path(buf);
    }
#endif
    return {};
}

inline std::filesystem::path save_scene_file_dialog(const std::wstring& default_name = L"my_scene.nscene") {
    OsDialogScope scope{};
#ifdef _WIN32
    wchar_t buf[4096]{};
    wcsncpy_s(buf, default_name.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = L"NOVA Scene (*.nscene)\0*.nscene\0All Files (*.*)\0*.*\0";
    ofn.lpstrDefExt = L"nscene";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
    ofn.lpstrTitle = L"NOVA PRISM — Save Scene";
    ofn.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    if (GetSaveFileNameW(&ofn)) {
        return std::filesystem::path(buf);
    }
#else
    (void)default_name;
#endif
    return {};
}


inline std::filesystem::path save_sim_cache_file_dialog(const std::wstring& default_name = L"rigid_cache.novasim") {
    OsDialogScope scope{};
#ifdef _WIN32
    wchar_t buf[4096]{};
    wcsncpy_s(buf, default_name.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = L"NOVA Physics Cache (*.novasim)\0*.novasim\0All Files (*.*)\0*.*\0";
    ofn.lpstrDefExt = L"novasim";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
    ofn.lpstrTitle = L"NOVA Studio — Save Rigid Body Simulation Cache (.novasim)";
    ofn.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    if (GetSaveFileNameW(&ofn)) {
        return std::filesystem::path(buf);
    }
#else
    (void)default_name;
#endif
    return {};
}


inline std::filesystem::path open_sim_cache_file_dialog() {
    OsDialogScope scope{};
#ifdef _WIN32
    wchar_t buf[4096]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = L"NOVA Physics Cache (*.novasim)\0*.novasim\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
    ofn.lpstrTitle = L"NOVA Studio — Load Rigid Body Simulation Cache (.novasim)";
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        return std::filesystem::path(buf);
    }
#endif
    return {};
}

inline std::filesystem::path open_wav_file_dialog() {
#ifdef _WIN32
    wchar_t buf[4096]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = L"Audio (*.wav;*.ogg)\0*.wav;*.ogg\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
    ofn.lpstrTitle = L"NOVA Pawn Studio — Select Sound (.wav / .ogg)";
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        return std::filesystem::path(buf);
    }
#endif
    return {};
}

inline std::filesystem::path open_pawn_file_dialog() {
#ifdef _WIN32
    wchar_t buf[4096]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = L"NOVA Pawn Blueprint (*.nova.pawn.json)\0*.nova.pawn.json\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
    ofn.lpstrTitle = L"NOVA Pawn Studio — Open Pawn Asset";
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        return std::filesystem::path(buf);
    }
#endif
    return {};
}

inline std::filesystem::path save_pawn_file_dialog(const std::wstring& default_name = L"Hero_Pawn.nova.pawn.json") {
#ifdef _WIN32
    wchar_t buf[4096]{};
    wcsncpy_s(buf, default_name.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = L"NOVA Pawn Blueprint (*.nova.pawn.json)\0*.nova.pawn.json\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
    ofn.lpstrTitle = L"NOVA Pawn Studio — Save Pawn Asset";
    ofn.Flags = OFN_EXPLORER | OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    if (GetSaveFileNameW(&ofn)) {
        return std::filesystem::path(buf);
    }
#else
    (void)default_name;
#endif
    return {};
}


inline std::filesystem::path pick_folder_dialog(const std::wstring& title = L"NOVA PRISM — Select Export Folder") {
#ifdef _WIN32
    const HRESULT hr_init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool did_init = SUCCEEDED(hr_init);
    std::filesystem::path result{};
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_IFileOpenDialog,
                                   reinterpret_cast<void**>(&dlg))) && dlg) {
        DWORD opts = 0;
        if (SUCCEEDED(dlg->GetOptions(&opts))) {
            dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        }
        dlg->SetTitle(title.c_str());
        if (SUCCEEDED(dlg->Show(GetActiveWindow()))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item)) && item) {
                PWSTR psz = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &psz)) && psz) {
                    result = std::filesystem::path(psz);
                    CoTaskMemFree(psz);
                }
                item->Release();
            }
        }
        dlg->Release();
    }
    if (did_init) CoUninitialize();
    return result;
#else
    (void)title;
    return {};
#endif
}

inline void open_folder_in_explorer(const std::filesystem::path& folder) {
#ifdef _WIN32
    if (!folder.empty()) {
        ShellExecuteW(nullptr, L"open", folder.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
#else
    (void)folder;
#endif
}

inline std::filesystem::path open_html_file_dialog() {
    OsDialogScope scope{};
#ifdef _WIN32
    wchar_t buf[4096]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = L"HTML Game UI (*.html;*.htm)\0*.html;*.htm\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
    ofn.lpstrTitle = L"NOVA Game UI Studio — Import HTML File";
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        return std::filesystem::path(buf);
    }
#endif
    return {};
}

inline std::filesystem::path open_ui_image_file_dialog() {
    OsDialogScope scope{};
#ifdef _WIN32
    wchar_t buf[4096]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = L"UI Images (*.png;*.jpg;*.jpeg;*.bmp;*.tga)\0*.png;*.jpg;*.jpeg;*.bmp;*.tga\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
    ofn.lpstrTitle = L"NOVA Game UI Studio — Import PNG / JPG Icon";
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        return std::filesystem::path(buf);
    }
#endif
    return {};
}

inline bool copy_utf8_to_clipboard(std::string_view text) {
#ifdef _WIN32
    if (!OpenClipboard(GetActiveWindow())) return false;
    EmptyClipboard();
    const int wlen = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, static_cast<SIZE_T>(wlen + 1) * sizeof(wchar_t));
    if (!hmem) {
        CloseClipboard();
        return false;
    }
    if (auto* ptr = static_cast<wchar_t*>(GlobalLock(hmem))) {
        if (wlen > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), ptr, wlen);
        ptr[wlen] = L'\0';
        GlobalUnlock(hmem);
        SetClipboardData(CF_UNICODETEXT, hmem);
        CloseClipboard();
        return true;
    }
    GlobalFree(hmem);
    CloseClipboard();
#else
    (void)text;
#endif
    return false;
}

inline std::string paste_utf8_from_clipboard() {
    std::string out;
#ifdef _WIN32
    if (!OpenClipboard(GetActiveWindow())) return out;
    HANDLE hdata = GetClipboardData(CF_UNICODETEXT);
    if (hdata) {
        if (const auto* wptr = static_cast<const wchar_t*>(GlobalLock(hdata))) {
            const int ulen = WideCharToMultiByte(CP_UTF8, 0, wptr, -1, nullptr, 0, nullptr, nullptr);
            if (ulen > 1) {
                out.resize(static_cast<std::size_t>(ulen - 1));
                WideCharToMultiByte(CP_UTF8, 0, wptr, -1, out.data(), ulen, nullptr, nullptr);
            }
            GlobalUnlock(hdata);
        }
    }
    CloseClipboard();
#endif
    return out;
}

} // namespace nova::craft
