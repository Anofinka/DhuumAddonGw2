// Czyta z ekranu alert "<nick> is afflicted!" (Windows OCR). Tylko odczyt obrazu.
// Dolaczane w main.cpp po deklaracji Bombs i Lock.
#pragma once
#include <atomic>
#include <thread>
#include <cctype>
#ifdef _MSC_VER
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>
#pragma comment(lib, "windowsapp")
#pragma comment(lib, "gdi32")
#endif

static bool OcrOn = true, OcrShowArea = false;
static float AreaX = 0.35f, AreaY = 0.17f, AreaW = 0.30f, AreaH = 0.06f;   // czesci okna gry
static std::string OcrStatus = "starting", OcrLast;
static std::atomic<bool> OcrRun{ false };
static std::thread* OcrThread = nullptr;

// Wywolywane z watku OCR po rozpoznaniu popupu; name to sam tekst przed "is afflicted"
static void OnAlert(const std::string& name) {
    static ULONGLONG lastSeen = 0;
    ULONGLONG now = GetTickCount64();
    bool isNew = now - lastSeen > 1500;     // ten sam popup wisi kilka sekund
    lastSeen = now;
    if (!isNew) return;
    std::lock_guard<std::mutex> g(Lock);
    Bombs.clear();                          // zawsze tylko jedna osoba
    Bombs[2] = { name, now, BOMB_MS, false };
}

static std::string Lower(std::string s) {
    for (char& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return s;
}

#ifdef _MSC_VER
static void OcrLoop() {
    using namespace winrt::Windows::Media::Ocr;
    using namespace winrt::Windows::Graphics::Imaging;
    try {
        winrt::init_apartment();
        OcrEngine engine = OcrEngine::TryCreateFromLanguage(winrt::Windows::Globalization::Language(L"en-US"));
        if (!engine) engine = OcrEngine::TryCreateFromUserProfileLanguages();
        if (!engine) {
            std::lock_guard<std::mutex> g(Lock);
            OcrStatus = "no OCR language installed in Windows";
            return;
        }
        while (OcrRun) {
            Sleep(250);
            float x, y, w, h;
            { std::lock_guard<std::mutex> g(Lock);
              if (!OcrOn) continue;
              x = AreaX; y = AreaY; w = AreaW; h = AreaH; }

            HWND win = GetForegroundWindow();
            DWORD pid = 0;
            GetWindowThreadProcessId(win, &pid);
            if (pid != GetCurrentProcessId()) continue;   // tylko gdy gra jest na wierzchu
            RECT rc;
            POINT org{ 0, 0 };
            if (!GetClientRect(win, &rc) || !ClientToScreen(win, &org)) continue;
            int sw = static_cast<int>(rc.right * w), sh = static_cast<int>(rc.bottom * h);
            if (sw < 40 || sh < 20) continue;
            int zoom = sw * 2 <= 2500 ? 2 : 1;
            int dw = sw * zoom, dh = sh * zoom;

            BITMAPINFO bi{};
            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bi.bmiHeader.biWidth = dw;
            bi.bmiHeader.biHeight = -dh;
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            void* bits = nullptr;
            HDC screen = GetDC(nullptr);
            HDC mem = CreateCompatibleDC(screen);
            HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            if (bmp) {
                HGDIOBJ old = SelectObject(mem, bmp);
                SetStretchBltMode(mem, HALFTONE);
                StretchBlt(mem, 0, 0, dw, dh, screen, org.x + static_cast<int>(rc.right * x),
                           org.y + static_cast<int>(rc.bottom * y), sw, sh, SRCCOPY);
                GdiFlush();
                uint32_t size = static_cast<uint32_t>(dw) * dh * 4;
                winrt::Windows::Storage::Streams::Buffer buf(size);
                buf.Length(size);
                const uint8_t* in = static_cast<const uint8_t*>(bits);
                uint8_t* out = buf.data();
                for (uint32_t i = 0; i < size; i += 4) {
                    int lo = in[i], hi = in[i];
                    for (int k = 1; k < 3; k++) {
                        if (in[i + k] < lo) lo = in[i + k];
                        if (in[i + k] > hi) hi = in[i + k];
                    }
                    uint8_t v = (lo > 160 && hi - lo < 50) ? 0 : 255;
                    out[i] = out[i + 1] = out[i + 2] = v;
                    out[i + 3] = 255;
                }
                auto image = SoftwareBitmap::CreateCopyFromBuffer(buf, BitmapPixelFormat::Bgra8, dw, dh);
                auto result = engine.RecognizeAsync(image).get();
                std::string all;
                for (auto const& line : result.Lines()) {
                    all += winrt::to_string(line.Text()) + " ";
                    auto words = line.Words();
                    for (uint32_t i = 2; i < words.Size(); i++) {
                        if (Lower(winrt::to_string(words.GetAt(i).Text())).rfind("afflict", 0) != 0) continue;
                        std::string verb = Lower(winrt::to_string(words.GetAt(i - 1).Text()));
                        if (verb != "is" && verb != "are") continue;

                        // nick: tylko slowa tuz obok "is", tej samej wysokosci
                        auto end = words.GetAt(i).BoundingRect();
                        float left = words.GetAt(i - 1).BoundingRect().X;
                        std::string name;
                        for (int j = static_cast<int>(i) - 2; j >= 0; j--) {
                            auto r = words.GetAt(j).BoundingRect();
                            if (left - (r.X + r.Width) > end.Height * 1.2f) break;
                            if (r.Height > end.Height * 1.5f || r.Height < end.Height * 0.5f) break;
                            std::string word = winrt::to_string(words.GetAt(j).Text());
                            name = name.empty() ? word : word + " " + name;
                            left = r.X;
                        }
                        if (name.empty()) continue;

                        // popup jest na srodku ekranu, nicki na mapie zwykle nie
                        float mid = (left + end.X + end.Width) / 2.0f;
                        float onScreen = x + w * (mid / dw);
                        if (onScreen > 0.44f && onScreen < 0.56f) OnAlert(name);
                    }
                }
                { std::lock_guard<std::mutex> g(Lock);
                  OcrStatus = "running";
                  if (!all.empty()) OcrLast = all; }
                SelectObject(mem, old);
                DeleteObject(bmp);
            }
            DeleteDC(mem);
            ReleaseDC(nullptr, screen);
        }
    } catch (winrt::hresult_error const& err) {
        std::lock_guard<std::mutex> g(Lock);
        OcrStatus = "error: " + winrt::to_string(err.message());
    }
}
#else
static void OcrLoop() {}
#endif

static std::string OcrPath() {
    return std::string(API->Paths_GetAddonDirectory("DhuumBomb")) + "\\ocr2.txt";
}
static void OcrSave() {
    if (FILE* f = fopen(OcrPath().c_str(), "w")) {
        fprintf(f, "%d %f %f %f %f", OcrOn ? 1 : 0, AreaX, AreaY, AreaW, AreaH);
        fclose(f);
    }
}
static void OcrStart() {
    if (FILE* f = fopen(OcrPath().c_str(), "r")) {
        int on = 1;
        float x, y, w, h;
        if (fscanf(f, "%d %f %f %f %f", &on, &x, &y, &w, &h) == 5) {
            OcrOn = on != 0; AreaX = x; AreaY = y; AreaW = w; AreaH = h;
        }
        fclose(f);
    }
    OcrRun = true;
    OcrThread = new std::thread(OcrLoop);
}
static void OcrStop() {
    OcrRun = false;
    if (OcrThread) { OcrThread->join(); delete OcrThread; OcrThread = nullptr; }
}
static void OcrDrawArea() {
    if (!OcrShowArea) return;
    ImVec2 s = ImGui::GetIO().DisplaySize;
    ImVec2 a(s.x * AreaX - 3, s.y * AreaY - 3), b(s.x * (AreaX + AreaW) + 3, s.y * (AreaY + AreaH) + 3);
    ImGui::GetForegroundDrawList()->AddRect(a, b, IM_COL32(0, 255, 0, 255), 0.0f, 0, 2.0f);
}
static void OcrOptions() {
    ImGui::Separator();
    ImGui::Checkbox("Read screen alert (OCR)", &OcrOn);
    ImGui::Text("OCR: %s", OcrStatus.c_str());
    ImGui::TextWrapped("Last read: %s", OcrLast.c_str());
    ImGui::Checkbox("Show scan area", &OcrShowArea);
    ImGui::SliderFloat("Area left", &AreaX, 0.0f, 0.8f, "%.2f");
    ImGui::SliderFloat("Area top", &AreaY, 0.0f, 0.8f, "%.2f");
    ImGui::SliderFloat("Area width", &AreaW, 0.1f, 0.8f, "%.2f");
    ImGui::SliderFloat("Area height", &AreaH, 0.03f, 0.3f, "%.2f");
}
