// Build in a VS x64 developer shell from the repo root:
// cl /std:c++20 /EHsc /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX tests\browser_grab.cpp user32.lib gdi32.lib dwmapi.lib advapi32.lib
// Pass one or more paths to chrome.dll / msedge.dll. Only reads resources.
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
    for (int size : {32, 24, 28, 36, 40, 48, 56, 64, 80, 96, 128, 256}) {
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
    for (auto id : {IDC_ARROW, IDC_HAND, IDC_CROSS, IDC_IBEAM, IDC_SIZEALL, IDC_WAIT}) {
        if (fc::MatchGrabCursor(LoadCursorW(nullptr, id)) != CursorShape::Count) return 3;
    }
    for (int i = 1; i < argc; ++i) {
        HMODULE module = LoadLibraryExW(argv[i], nullptr,
            LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
        if (!module) return 4;
        Results result;
        BOOL ok = EnumResourceNamesW(module, RT_GROUP_CURSOR, CheckCursor, LONG_PTR(&result));
        FreeLibrary(module);
        std::printf("%u sizes and copies, %u grab, %u grabbing\n",
                    result.tested, result.open, result.closed);
        if (!ok || !result.valid || result.open != 1 || result.closed != 1) return 5;
    }
    return 0;
}
