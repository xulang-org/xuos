#include <windows.h>

static const char g_class_name[] = "XuOSWin32DemoClass";

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);

            /* Dark Fluent window background */
            HBRUSH bg = CreateSolidBrush(RGB(22, 27, 40));
            FillRect(hdc, &rc, bg);
            DeleteObject(bg);

            /* Blue accent header bar */
            RECT hdr = {0, 0, rc.right, 6};
            HBRUSH acc = CreateSolidBrush(RGB(76, 194, 255));
            FillRect(hdc, &hdr, acc);
            DeleteObject(acc);

            /* Title & subtitle */
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(240, 245, 255));
            const char *t1 = "Hello from native Windows Win32 PE32+!";
            TextOutA(hdc, 28, 28, t1, lstrlenA(t1));

            SetTextColor(hdc, RGB(158, 178, 212));
            const char *t2 = "Compiled with x86_64-w64-mingw32-gcc (-luser32 -lgdi32)";
            TextOutA(hdc, 28, 52, t2, lstrlenA(t2));

            /* 4 GDI color swatch cards */
            COLORREF cols[4] = {
                RGB(240, 92, 86),
                RGB(245, 184, 52),
                RGB(60, 198, 115),
                RGB(76, 152, 250)
            };
            const char *labels[4] = {"USER32", "GDI32", "PE-RELRO", "ASLR"};
            HPEN border = CreatePen(PS_SOLID, 1, RGB(96, 120, 160));
            SelectObject(hdc, border);
            for (int i = 0; i < 4; i++) {
                int x = 28 + i * 176;
                HBRUSH cb = CreateSolidBrush(cols[i]);
                SelectObject(hdc, cb);
                Rectangle(hdc, x, 92, x + 156, 176);
                DeleteObject(cb);
                SetTextColor(hdc, RGB(255, 255, 255));
                TextOutA(hdc, x + 16, 126, labels[i], lstrlenA(labels[i]));
            }

            /* Pipeline card */
            HBRUSH card = CreateSolidBrush(RGB(34, 42, 60));
            SelectObject(hdc, card);
            Rectangle(hdc, 28, 206, 712, 344);
            DeleteObject(card);

            SetTextColor(hdc, RGB(120, 224, 160));
            const char *t3 = "Status: PE32+ IAT -> Ring-3 XuWin32 (/lib/libxuwin32.elf) -> /dev/fb0";
            TextOutA(hdc, 48, 232, t3, lstrlenA(t3));

            SetTextColor(hdc, RGB(214, 224, 242));
            const char *t4 = "ABI: Microsoft x64 ms_abi callbacks into guest WndProc(WM_PAINT)";
            TextOutA(hdc, 48, 264, t4, lstrlenA(t4));

            HBRUSH b1 = CreateSolidBrush(RGB(60, 198, 115));
            RECT r1 = {48, 294, 260, 320};
            FillRect(hdc, &r1, b1);
            DeleteObject(b1);

            HBRUSH b2 = CreateSolidBrush(RGB(76, 152, 250));
            RECT r2 = {272, 294, 484, 320};
            FillRect(hdc, &r2, b2);
            DeleteObject(b2);

            HBRUSH b3 = CreateSolidBrush(RGB(178, 114, 248));
            RECT r3 = {496, 294, 692, 320};
            FillRect(hdc, &r3, b3);
            DeleteObject(b3);

            DeleteObject(border);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

void WinMainCRTStartup(void) {
    WNDCLASSEXA wc;
    unsigned char *p = (unsigned char *)&wc;
    for (unsigned i = 0; i < sizeof(wc); i++) p[i] = 0;
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hbrBackground = (HBRUSH)(uintptr_t)4;
    wc.lpszClassName = g_class_name;
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    RegisterClassExA(&wc);

    HWND hwnd = CreateWindowExA(
        0, g_class_name, "XuOS Win32 - Native PE32+ Desktop App",
        WS_OVERLAPPEDWINDOW, 250, 150, 740, 420,
        NULL, NULL, NULL, NULL
    );
    if (!hwnd) {
        ExitProcess(1);
    }
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    ExitProcess(0);
}
