#include <Windows.h>
#include <Shlwapi.h>
#include <winrt/Windows.Foundation.h>
#include "windows_quiethours_h.h"

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    winrt::Windows::Foundation::Uri uri(L"https://ayugram.one");
    (void)PathFileExistsW(L"AyuGram.exe");
    (void)CLSID_QuietHoursSettings;
    return uri.Domain().empty() ? 1 : 0;
}
