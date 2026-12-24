// Dzwiek alertu: wylaczony / glos systemowy Windows (domyslnie "bomb") / wlasny plik mp3 lub wav.
#pragma once
#include <sapi.h>
#include <thread>
#include <algorithm>
#include <string>
#pragma comment(lib, "sapi")
#pragma comment(lib, "ole32")
#pragma comment(lib, "winmm")

static int  SoundMode = 1;                 // 0 = off, 1 = glos, 2 = plik
static int  SoundVolume = 100;             // 0-100
static char SoundWord[64] = "bomb";
static char SoundFile[512] = "";

static std::wstring Wide(const char* s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], n);
    return w;
}

static void SpeakThread(std::wstring text, int volume) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return;
    ISpVoice* voice = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice,
                                   reinterpret_cast<void**>(&voice))) && voice) {
        voice->SetVolume(static_cast<USHORT>(volume));
        voice->Speak(text.c_str(), SPF_DEFAULT, nullptr);
        voice->Release();
    }
    CoUninitialize();
}

static void PlayAlert() {
    if (SoundMode == 1) {
        std::thread(SpeakThread, Wide(SoundWord), SoundVolume).detach();
    } else if (SoundMode == 2 && SoundFile[0]) {
        std::string p = SoundFile;                       // wklejone "Kopiuj jako sciezke" ma cudzyslowy
        p.erase(std::remove(p.begin(), p.end(), '"'), p.end());
        std::wstring open = L"open \"" + Wide(p.c_str()) + L"\" type mpegvideo alias dhuumbomb";
        mciSendStringW(L"close dhuumbomb", nullptr, 0, nullptr);
        if (mciSendStringW(open.c_str(), nullptr, 0, nullptr) == 0) {
            std::wstring vol = L"setaudio dhuumbomb volume to " + std::to_wstring(SoundVolume * 10);
            mciSendStringW(vol.c_str(), nullptr, 0, nullptr);
            mciSendStringW(L"play dhuumbomb from 0", nullptr, 0, nullptr);
        }
    }
}

static std::string SoundPath() {
    return std::string(API->Paths_GetAddonDirectory("DhuumBomb")) + "\\sound.txt";
}
static void SoundSave() {
    if (FILE* f = fopen(SoundPath().c_str(), "w")) {
        fprintf(f, "%d\n%d\n%s\n%s\n", SoundMode, SoundVolume, SoundWord, SoundFile);
        fclose(f);
    }
}
static void SoundLoad() {
    FILE* f = fopen(SoundPath().c_str(), "r");
    if (!f) return;
    char line[600];
    if (fgets(line, sizeof line, f)) SoundMode = atoi(line);
    if (fgets(line, sizeof line, f)) SoundVolume = atoi(line);
    if (fgets(line, sizeof line, f)) { line[strcspn(line, "\r\n")] = 0; strncpy(SoundWord, line, sizeof SoundWord - 1); }
    if (fgets(line, sizeof line, f)) { line[strcspn(line, "\r\n")] = 0; strncpy(SoundFile, line, sizeof SoundFile - 1); }
    fclose(f);
    if (SoundMode < 0 || SoundMode > 2) SoundMode = 1;
    if (SoundVolume < 0 || SoundVolume > 100) SoundVolume = 100;
}
static void SoundOptions() {
    ImGui::Separator();
    ImGui::RadioButton("Sound off", &SoundMode, 0); ImGui::SameLine();
    ImGui::RadioButton("Voice", &SoundMode, 1); ImGui::SameLine();
    ImGui::RadioButton("Custom file", &SoundMode, 2);
    ImGui::SliderInt("Volume", &SoundVolume, 0, 100);
    if (SoundMode == 1) ImGui::InputText("Word to say", SoundWord, sizeof SoundWord);
    if (SoundMode == 2) ImGui::InputText("File path (mp3/wav)", SoundFile, sizeof SoundFile);
    if (ImGui::Button("Test sound")) PlayAlert();
}
