// Build in a VS x64 developer shell from the repo root:
// cl /std:c++20 /EHsc /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX tests\browser_grab.cpp user32.lib gdi32.lib dwmapi.lib advapi32.lib
// Pass paths to chrome.dll / msedge.dll or ieframe.dll (pan hands).
// Only reads resources, never installs or hides a system cursor.
#include "../src/cursor_guard.cpp"
#include <cstdio>

using fc::CursorShape;

struct Results {
    unsigned tested = 0, open = 0, closed = 0;
    bool valid = true;
};

BOOL CALLBACK CheckCursor(HMODULE module, LPCWSTR, LPWSTR name, LONG_PTR data) {
    auto& result = *reinterpret_cast<Results*>(data);
    CursorShape expected = CursorShape::Count;
    for (int size : {32, 16, 18, 20, 21, 22, 24, 25, 26, 27, 28, 36, 40, 48, 56, 64, 80, 96, 128, 256}) {
        auto cursor = static_cast<HCURSOR>(LoadImageW(module, name, IMAGE_CURSOR, size, size, 0));
        if (!cursor) return FALSE;
        auto shape = fc::MatchGrabCursor(cursor);
        HCURSOR copy = CopyIcon(cursor);
        if (size == 32) {
            expected = shape;
            result.open += shape == CursorShape::Grab;
            result.closed += shape == CursorShape::Grabbing;
        }
        if (shape != expected || !copy || fc::MatchGrabCursor(copy) != expected) {
            std::printf("Unexpected match at size %d, resource %zu\n", size, size_t(name));
            result.valid = false;
        }
        if (copy) DestroyCursor(copy);
        DestroyCursor(cursor);
        ++result.tested;
    }
    return TRUE;
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) return 2;
    for (auto id : {IDC_ARROW, IDC_HAND, IDC_CROSS, IDC_IBEAM, IDC_SIZEALL, IDC_WAIT,
                    IDC_NO, IDC_HELP, IDC_UPARROW, IDC_SIZEWE, IDC_SIZENS, IDC_APPSTARTING}) {
        if (fc::MatchGrabCursor(LoadCursorW(nullptr, id)) != CursorShape::Count) return 3;
    }
    for (int i = 1; i < argc; ++i) {
        HMODULE module = LoadLibraryExW(argv[i], nullptr,
            LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
        if (!module) return 4;
        // The Windows pan pair is independent of Chromium's window classes,
        // resource numbers, hotspot and cursor artwork.
        if (wcsstr(argv[i], L"ieframe.dll")) {
            for (int size : {16, 18, 20, 22, 24, 25, 26, 32, 40, 48, 64, 96}) {
                for (int id : {104, 105}) {
                    auto hand = static_cast<HCURSOR>(LoadImageW(module, MAKEINTRESOURCEW(id),
                                                                IMAGE_CURSOR, size, size, 0));
                    if (!hand) return 6;
                    const auto shape = fc::MatchGrabCursor(hand);
                    DestroyCursor(hand);
                    if (shape != (id == 104 ? CursorShape::Grab : CursorShape::Grabbing)) return 7;
                }
            }
            FreeLibrary(module);
            std::puts("Windows open and closed pan cursors passed");
            continue;
        }
        Results result;
        BOOL ok = EnumResourceNamesW(module, RT_GROUP_CURSOR, CheckCursor, LONG_PTR(&result));
        FreeLibrary(module);
        std::printf("%u sizes and copies, %u grab, %u grabbing\n",
                    result.tested, result.open, result.closed);
        if (!ok || !result.valid || result.open != 1 || result.closed != 1) return 5;
    }
    return 0;
}
