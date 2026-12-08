#include "nova/core/crash_reporter.hpp"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <format>
#include <fstream>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#endif

namespace nova::crash {

namespace {

std::filesystem::path g_crash_dir{"crashes"};
std::string g_app_name{"NOVA Studio 1.0"};

std::string timestamp_tag() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_v{};
#ifdef _WIN32
    localtime_s(&tm_v, &tt);
#else
    localtime_r(&tt, &tm_v);
#endif
    char buf[32]{};
    std::strftime(buf, sizeof(buf), "%Y%m%d_%H%M%S", &tm_v);
    return std::string(buf);
}

#ifdef _WIN32
const char* exception_code_name(DWORD code) noexcept {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:         return "EXCEPTION_ACCESS_VIOLATION";
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:    return "EXCEPTION_ARRAY_BOUNDS_EXCEEDED";
        case EXCEPTION_BREAKPOINT:               return "EXCEPTION_BREAKPOINT";
        case EXCEPTION_DATATYPE_MISALIGNMENT:    return "EXCEPTION_DATATYPE_MISALIGNMENT";
        case EXCEPTION_FLT_DIVIDE_BY_ZERO:       return "EXCEPTION_FLT_DIVIDE_BY_ZERO";
        case EXCEPTION_ILLEGAL_INSTRUCTION:      return "EXCEPTION_ILLEGAL_INSTRUCTION";
        case EXCEPTION_IN_PAGE_ERROR:            return "EXCEPTION_IN_PAGE_ERROR";
        case EXCEPTION_INT_DIVIDE_BY_ZERO:       return "EXCEPTION_INT_DIVIDE_BY_ZERO";
        case EXCEPTION_PRIV_INSTRUCTION:         return "EXCEPTION_PRIV_INSTRUCTION";
        case EXCEPTION_STACK_OVERFLOW:           return "EXCEPTION_STACK_OVERFLOW";
        default:                                 return "UNKNOWN_EXCEPTION";
    }
}

using MiniDumpWriteDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
                                          PMINIDUMP_EXCEPTION_INFORMATION,
                                          PMINIDUMP_USER_STREAM_INFORMATION,
                                          PMINIDUMP_CALLBACK_INFORMATION);
using SymInitializeFn = BOOL(WINAPI*)(HANDLE, PCSTR, BOOL);
using SymFromAddrFn = BOOL(WINAPI*)(HANDLE, DWORD64, PDWORD64, PSYMBOL_INFO);

LONG WINAPI nova_unhandled_exception_filter(EXCEPTION_POINTERS* ep) {
    std::error_code ec;
    std::filesystem::create_directories(g_crash_dir, ec);
    const std::string tag = timestamp_tag();
    const std::filesystem::path txt_path = g_crash_dir / ("nova_crash_" + tag + ".txt");
    const std::filesystem::path dmp_path = g_crash_dir / ("nova_crash_" + tag + ".dmp");

    HMODULE dbghelp = LoadLibraryA("dbghelp.dll");
    HANDLE proc = GetCurrentProcess();

    // 1. Write human-readable crash report
    if (std::FILE* f = std::fopen(txt_path.string().c_str(), "w")) {
        const DWORD code = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionCode : 0u;
        const void* addr = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionAddress : nullptr;
        std::fprintf(f, "=== %s CRASH REPORT ===\n", g_app_name.c_str());
        std::fprintf(f, "Timestamp: %s\n", tag.c_str());
        std::fprintf(f, "Exception: 0x%08lX (%s)\n", static_cast<unsigned long>(code), exception_code_name(code));
        std::fprintf(f, "Address:   0x%p\n", addr);

        MEMORYSTATUSEX mem{};
        mem.dwLength = sizeof(mem);
        if (GlobalMemoryStatusEx(&mem)) {
            std::fprintf(f, "System RAM: %llu MB free / %llu MB total (%lu%% used)\n",
                         static_cast<unsigned long long>(mem.ullAvailPhys / (1024ull * 1024ull)),
                         static_cast<unsigned long long>(mem.ullTotalPhys / (1024ull * 1024ull)),
                         static_cast<unsigned long>(mem.dwMemoryLoad));
        }

        // Capture stack trace
        void* frames[48]{};
        const USHORT n_frames = CaptureStackBackTrace(0, 48, frames, nullptr);
        auto sym_init = dbghelp ? reinterpret_cast<SymInitializeFn>(GetProcAddress(dbghelp, "SymInitialize")) : nullptr;
        auto sym_from = dbghelp ? reinterpret_cast<SymFromAddrFn>(GetProcAddress(dbghelp, "SymFromAddr")) : nullptr;
        const bool sym_ok = (sym_init && sym_from && sym_init(proc, nullptr, TRUE));
        std::fprintf(f, "\nStack Trace (%u frames):\n", static_cast<unsigned>(n_frames));
        alignas(SYMBOL_INFO) char sym_buf[sizeof(SYMBOL_INFO) + 256]{};
        auto* sym = reinterpret_cast<SYMBOL_INFO*>(sym_buf);
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 255;
        for (USHORT i = 0; i < n_frames; ++i) {
            DWORD64 disp = 0;
            if (sym_ok && sym_from(proc, reinterpret_cast<DWORD64>(frames[i]), &disp, sym)) {
                std::fprintf(f, "  #%02u  0x%p  %s + 0x%llX\n",
                             static_cast<unsigned>(i), frames[i], sym->Name, static_cast<unsigned long long>(disp));
            } else {
                std::fprintf(f, "  #%02u  0x%p\n", static_cast<unsigned>(i), frames[i]);
            }
        }
        std::fprintf(f, "\nMiniDump: %s\n", dmp_path.string().c_str());
        std::fflush(f);
        std::fclose(f);
    }

    // 2. Write Windows MiniDump (.dmp)
    if (dbghelp) {
        if (auto write_dump = reinterpret_cast<MiniDumpWriteDumpFn>(GetProcAddress(dbghelp, "MiniDumpWriteDump"))) {
            HANDLE hf = CreateFileW(dmp_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hf != INVALID_HANDLE_VALUE) {
                MINIDUMP_EXCEPTION_INFORMATION mei{};
                mei.ThreadId = GetCurrentThreadId();
                mei.ExceptionPointers = ep;
                mei.ClientPointers = FALSE;
                write_dump(proc, GetCurrentProcessId(), hf, MiniDumpNormal, ep ? &mei : nullptr, nullptr, nullptr);
                CloseHandle(hf);
            }
        }
        FreeLibrary(dbghelp);
    }

    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

} // namespace

void install_crash_handler(const std::filesystem::path& crash_dir, std::string_view app_name) {
    g_crash_dir = crash_dir.empty() ? std::filesystem::path("crashes") : crash_dir;
    g_app_name = app_name.empty() ? std::string("NOVA Studio 1.0") : std::string(app_name);
#ifdef _WIN32
    SetUnhandledExceptionFilter(nova_unhandled_exception_filter);
#endif
}

std::filesystem::path crash_directory() {
    return g_crash_dir;
}

std::filesystem::path write_diagnostic_snapshot(std::string_view summary_block) {
    std::error_code ec;
    std::filesystem::create_directories(g_crash_dir, ec);
    const std::filesystem::path p = g_crash_dir / ("nova_diag_" + timestamp_tag() + ".txt");
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return {};
    out << "=== " << g_app_name << " DIAGNOSTIC SNAPSHOT ===\n";
    out << "Timestamp: " << timestamp_tag() << "\n\n";
    out << summary_block << "\n";
#ifdef _WIN32
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem)) {
        out << "\nSystem RAM: " << (mem.ullAvailPhys / (1024ull * 1024ull))
            << " MB free / " << (mem.ullTotalPhys / (1024ull * 1024ull))
            << " MB total (" << mem.dwMemoryLoad << "% used)\n";
    }
#endif
    return out.good() ? p : std::filesystem::path{};
}

} // namespace nova::crash
