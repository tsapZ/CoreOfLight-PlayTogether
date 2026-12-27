// coop_window_standin: a window for the add-on to share in tests (cancel_test.py), off the screen, never in front, a new
// colour thirty times a second. Ends after a minute.
#include <windows.h>

static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM w, LPARAM l) {
  static int step = 0;
  if (message == WM_TIMER && w == 2) PostQuitMessage(0);
  if (message == WM_TIMER) {
    ++step;
    InvalidateRect(window, nullptr, FALSE);
    return 0;
  }
  if (message == WM_PAINT) {
    PAINTSTRUCT paint;
    const HDC dc = BeginPaint(window, &paint);
    const HBRUSH brush = CreateSolidBrush(RGB(step * 3 % 256, 80, 160));
    FillRect(dc, &paint.rcPaint, brush);
    DeleteObject(brush);
    EndPaint(window, &paint);
    return 0;
  }
  return DefWindowProcW(window, message, w, l);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
  WNDCLASSW c{};
  c.lpfnWndProc = Proc;
  c.hInstance = instance;
  c.lpszClassName = L"CoopWindowStandIn";
  RegisterClassW(&c);
  const HWND window = CreateWindowExW(WS_EX_NOACTIVATE, c.lpszClassName, L"Co-op test window", WS_OVERLAPPEDWINDOW, 20000, 100, 960, 540,
                                      nullptr, nullptr, instance, nullptr);
  if (!window) return 1;
  ShowWindow(window, SW_SHOWNOACTIVATE);
  SetTimer(window, 1, 33, nullptr);
  SetTimer(window, 2, 60000, nullptr);
  MSG message;
  while (GetMessageW(&message, nullptr, 0, 0) > 0) DispatchMessageW(&message);
  return 0;
}
