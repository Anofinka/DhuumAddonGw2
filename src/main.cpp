// DhuumBomb - addon do Nexusa: pokazuje bomby (Arcing Affliction) i moment na portal.
// Tylko informuje, niczego nie naciska za gracza.
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <mutex>
#include <string>
#include "../nexus/Nexus.h"
#include "../imgui/imgui.h"

// Uklad zgodny z ArcDPS / ArcDPS Integration
struct CombatEvent {
    uint64_t Time, SourceAgent, DestinationAgent;
    int32_t  Value, BuffDamage;
    uint32_t OverstackValue, SkillID;
    uint16_t SrcInst, DstInst, SrcMaster, DstMaster;
    uint8_t  IFF, Buff, Result, IsActivation, IsBuffRemove, IsNinety, IsFifty,
             IsMoving, IsStatechange, IsFlanking, IsShields, IsOffcycle, Pad[4];
};
struct AgentShort {
    char* Name; uintptr_t ID; uint32_t Profession, Specialization, IsSelf; uint16_t Team;
};
struct EvCombatData {
    CombatEvent* ev; AgentShort* src; AgentShort* dst;
    char* skillname; uint64_t id; uint64_t revision;
};

// Nazwa z angielskiego klienta gry
static const int BOMB_MS = 13000;   // czas bomby wg wiki GW2
static const char* BOMB_NAME = "Arcing Affliction";

struct Bomb { std::string name; ULONGLONG start; int duration; bool beeped; };

static AddonAPI_t* API = nullptr;
static AddonDefinition_t Def{};
static std::map<uintptr_t, Bomb> Bombs;
static std::mutex Lock;
static unsigned long long EventCount = 0;
static uint32_t BombID = 0;
static unsigned BombSeen = 0;
static bool Record = false;
static FILE* Rec = nullptr;
static unsigned RecLines = 0;
static float RedAt = 5.0f;      // od ktorej sekundy na czerwono
static float Scale = 1.8f, Alpha = 0.6f, PosX = 600.0f, PosY = 250.0f;
static bool Sound = true, Locked = false, ApplyPos = true;

// teksty do edycji w opcjach; {name} {time} {max} sa podmieniane
static char TextLine[128] = "{name}  {time} / {max}";
static char TextLate[128] = "{name}  {time} / {max}  PORTAL!";
static char TextEmpty[128] = "BOMB - drag me";

static std::string Format(const char* tpl, const std::string& name, int t, int max) {
    std::string out = tpl;
    auto put = [&out](const char* key, const std::string& val) {
        size_t pos = 0, len = strlen(key);
        while ((pos = out.find(key, pos)) != std::string::npos) {
            out.replace(pos, len, val);
            pos += val.size();
        }
    };
    put("{time}", std::to_string(t));
    put("{max}", std::to_string(max));
    put("{name}", name);      // na koncu, zeby nick nie byl dalej podmieniany
    return out;
}
static std::string TextsPath() {
    return std::string(API->Paths_GetAddonDirectory("DhuumBomb")) + "\\texts.txt";
}
static void LoadTexts() {
    FILE* f = fopen(TextsPath().c_str(), "r");
    if (!f) return;
    for (char* t : { TextLine, TextLate, TextEmpty }) {
        if (!fgets(t, 128, f)) break;
        t[strcspn(t, "\r\n")] = 0;
    }
    fclose(f);
}
static void SaveTexts() {
    if (FILE* f = fopen(TextsPath().c_str(), "w")) {
        fprintf(f, "%s\n%s\n%s\n", TextLine, TextLate, TextEmpty);
        fclose(f);
    }
}

static std::string SettingsPath() {
    const char* dir = API->Paths_GetAddonDirectory("DhuumBomb");
    CreateDirectoryA(dir, nullptr);
    return std::string(dir) + "\\settings.txt";
}
static void SaveSettings() {
    if (FILE* f = fopen(SettingsPath().c_str(), "w")) {
        fprintf(f, "%f %f %f %f %f %d %d", RedAt, Scale, Alpha, PosX, PosY, Sound ? 1 : 0, Locked ? 1 : 0);
        fclose(f);
    }
}
static void LoadSettings() {
    if (FILE* f = fopen(SettingsPath().c_str(), "r")) {
        int snd = 1, lck = 0;
        if (fscanf(f, "%f %f %f %f %f %d %d", &RedAt, &Scale, &Alpha, &PosX, &PosY, &snd, &lck) == 7) {
            Sound = snd != 0; Locked = lck != 0;
        }
        fclose(f);
    }
}

static void OnCombat(void* args) {
    auto* d = static_cast<EvCombatData*>(args);
    if (!d || !d->ev) return;
    std::lock_guard<std::mutex> g(Lock);
    EventCount++;
    CombatEvent* e = d->ev;
    const char* sn = d->skillname ? d->skillname : "?";
    bool isBomb = e->SkillID == 47646 || strcmp(sn, BOMB_NAME) == 0;   // 47646 = ID z wiki GW2

    // pelne nagranie: kazdy efekt i zmiana stanu, z godzina jak na czacie
    if (API && Record && RecLines < 200000 && (e->Buff || e->IsStatechange || e->IsBuffRemove)) {
        if (!Rec) {
            std::string dir = API->Paths_GetAddonDirectory("DhuumBomb");
            CreateDirectoryA(dir.c_str(), nullptr);
            Rec = fopen((dir + "\\record.txt").c_str(), "w");
        }
        if (Rec) {
            SYSTEMTIME t;
            GetLocalTime(&t);
            fprintf(Rec, "%02d:%02d:%02d id=%u name=%s state=%d remove=%d buff=%d value=%d buffdmg=%d src=%s%s dst=%s%s\n",
                    t.wHour, t.wMinute, t.wSecond, e->SkillID, sn, e->IsStatechange, e->IsBuffRemove,
                    e->Buff, e->Value, e->BuffDamage,
                    d->src && d->src->Name ? d->src->Name : "-", d->src && d->src->IsSelf ? "(SELF)" : "",
                    d->dst && d->dst->Name ? d->dst->Name : "-", d->dst && d->dst->IsSelf ? "(SELF)" : "");
            RecLines++;
        }
    }

    // diagnostyka: wszystko o bombie + pierwszy raz kazdy efekt na Tobie
    static std::set<uint32_t> seen;
    bool newOnSelf = e->Buff && d->dst && d->dst->IsSelf && seen.insert(e->SkillID).second;
    if (API && (isBomb || newOnSelf)) {
        std::string path = std::string(API->Paths_GetAddonDirectory("DhuumBomb"));
        CreateDirectoryA(path.c_str(), nullptr);
        if (FILE* f = fopen((path + "\\log.txt").c_str(), "a")) {
            fprintf(f, "id=%u name=%s state=%d act=%d remove=%d buff=%d value=%d buffdmg=%d\n",
                    e->SkillID, sn, e->IsStatechange, e->IsActivation, e->IsBuffRemove,
                    e->Buff, e->Value, e->BuffDamage);
            fclose(f);
        }
    }
    if (!isBomb) return;
    return;   // bomby pokazuje tylko popup z ekranu (ocr.h) i Alt+B
    BombID = e->SkillID;
    BombSeen++;

    if (e->IsBuffRemove) {          // przy zdjeciu efektu wlasciciel to "src"
        if (d->src) {               // bomba zniknela: licz 10 s od tego momentu
            std::string name = d->src->Name ? d->src->Name : "?";
            if (d->src->IsSelf) name += " (YOU)";
            Bombs[d->src->ID] = { name + " after", GetTickCount64(), BOMB_MS, false };
        }
        return;
    }
    // bez filtra na IsStatechange, bo nowsze arcdps moze tak zglaszac nalozenie efektu
    if (e->BuffDamage == 0 && e->Value > 0 && d->dst) {
        std::string name = d->dst->Name ? d->dst->Name : "?";
        if (d->dst->IsSelf) name += " (YOU)";
        if (!Bombs.count(d->dst->ID))
            Bombs[d->dst->ID] = { name, GetTickCount64(), e->Value, false };
    }
}

// --- arcdps wola te funkcje bezposrednio, bez ArcDPS Integration ---
struct ArcExports {
    uintptr_t Size; uint32_t Signature, ImGuiVersion; const char* Name; const char* Build;
    void *WndProc, *CombatSquad, *ImGuiRender, *ImGuiOptions, *CombatLocal, *WndProcFiltered, *ImGuiWindows;
};
static ArcExports g_Arc{};

static void ArcCombat(CombatEvent* ev, AgentShort* src, AgentShort* dst,
                      const char* skillname, uint64_t id, uint64_t revision) {
    EvCombatData d{ ev, src, dst, const_cast<char*>(skillname), id, revision };
    OnCombat(&d);
}
static ArcExports* ArcInit() {
    g_Arc.Size = sizeof(g_Arc);
    g_Arc.Signature = 0x0D4B0B01;
    g_Arc.ImGuiVersion = 18000;
    g_Arc.Name = "DhuumBomb";
    g_Arc.Build = "0.10";
    g_Arc.CombatSquad = reinterpret_cast<void*>(ArcCombat);
    g_Arc.CombatLocal = reinterpret_cast<void*>(ArcCombat);
    return &g_Arc;
}
static uintptr_t ArcRelease() { return 0; }

extern "C" __declspec(dllexport) void* get_init_addr(char*, void*, void*, HMODULE, void*, void*, uint32_t) {
    return reinterpret_cast<void*>(ArcInit);
}
extern "C" __declspec(dllexport) void* get_release_addr() {
    return reinterpret_cast<void*>(ArcRelease);
}

static const char* BIND = "DHUUMBOMB_START";
static void OnKey(const char*, bool isRelease) {
    if (isRelease) return;
    std::lock_guard<std::mutex> g(Lock);
    Bombs.clear();
    Bombs[1] = { "MANUAL", GetTickCount64(), BOMB_MS, false };   // drugi nacisk zaczyna od nowa
}

#include "ocr.h"

static void Render() {
    std::lock_guard<std::mutex> g(Lock);
    OcrDrawArea();
    ULONGLONG now = GetTickCount64();
    for (auto it = Bombs.begin(); it != Bombs.end();) {
        if (now - it->second.start >= static_cast<ULONGLONG>(it->second.duration)) it = Bombs.erase(it);
        else ++it;
    }
    // odblokowana ramka jest widoczna zawsze, zeby dalo sie ja ustawic
    if (Bombs.empty() && Locked) return;

    ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar |
                             ImGuiWindowFlags_NoFocusOnAppearing;
    if (Locked) flags |= ImGuiWindowFlags_NoInputs;   // klikniecia przechodza do gry
    if (ApplyPos) { ImGui::SetNextWindowPos(ImVec2(PosX, PosY)); ApplyPos = false; }
    ImGui::SetNextWindowBgAlpha(Alpha);
    if (ImGui::Begin("##DhuumBombFrame", nullptr, flags)) {
        ImGui::SetWindowFontScale(Scale);
        if (Bombs.empty()) ImGui::TextUnformatted(TextEmpty);
        for (auto& kv : Bombs) {
            Bomb& b = kv.second;
            float passed = (now - b.start) / 1000.0f;
            bool red = passed >= RedAt;
            if (red && !b.beeped) { b.beeped = true; if (Sound) MessageBeep(MB_ICONEXCLAMATION); }
            ImVec4 color = red ? ImVec4(1, 0.2f, 0.2f, 1) : ImVec4(1, 1, 1, 1);
            std::string line = Format(red ? TextLate : TextLine, b.name,
                                      static_cast<int>(passed), b.duration / 1000);
            ImGui::PushStyleColor(ImGuiCol_Text, color);
            ImGui::TextUnformatted(line.c_str());   // bez formatowania printf
            ImGui::PopStyleColor();
        }
        ImVec2 p = ImGui::GetWindowPos();
        PosX = p.x; PosY = p.y;
    }
    ImGui::End();
}

static void Options() {
    std::lock_guard<std::mutex> g(Lock);
    ImGui::Text("arcdps events: %llu", EventCount);
    ImGui::Text("Bomb ID: %u, bomb events: %u", BombID, BombSeen);
    ImGui::Checkbox("Lock frame", &Locked);
    ImGui::SliderFloat("Red from (s)", &RedAt, 1.0f, 13.0f, "%.0f");
    ImGui::SliderFloat("Text size", &Scale, 1.0f, 4.0f, "%.1f");
    ImGui::SliderFloat("Frame background", &Alpha, 0.0f, 1.0f, "%.2f");
    ImGui::Checkbox("Sound", &Sound);
    ImGui::Checkbox("Record events (record.txt)", &Record);
    ImGui::Text("Recorded lines: %u", RecLines);
    if (!Record && Rec) { fclose(Rec); Rec = nullptr; RecLines = 0; }
    ImGui::InputText("Text (normal)", TextLine, sizeof(TextLine));
    ImGui::InputText("Text (red)", TextLate, sizeof(TextLate));
    ImGui::InputText("Text (empty frame)", TextEmpty, sizeof(TextEmpty));
    ImGui::TextUnformatted("Tags: {name} {time} {max}");
    OcrOptions();
    if (ImGui::Button("Test bomb"))
        Bombs[0] = { "TEST", GetTickCount64(), BOMB_MS, false };
    if (ImGui::Button("Save settings")) { SaveSettings(); SaveTexts(); OcrSave(); }
}

static void Load(AddonAPI_t* api) {
    API = api;
    ImGui::SetCurrentContext(static_cast<ImGuiContext*>(api->ImguiContext));
    ImGui::SetAllocatorFunctions(
        reinterpret_cast<void* (*)(size_t, void*)>(api->ImguiMalloc),
        reinterpret_cast<void (*)(void*, void*)>(api->ImguiFree));
    LoadSettings();
    LoadTexts();
    OcrStart();
    ApplyPos = true;
    API->InputBinds_RegisterWithString(BIND, OnKey, "ALT+B");
    API->GUI_Register(RT_Render, Render);
    API->GUI_Register(RT_OptionsRender, Options);
}

static void Unload() {
    OcrStop();
    OcrSave();
    SaveSettings();
    SaveTexts();
    API->InputBinds_Deregister(BIND);
    API->GUI_Deregister(Render);
    API->GUI_Deregister(Options);
    Bombs.clear();
    Record = false;
    if (Rec) { fclose(Rec); Rec = nullptr; }
}

extern "C" __declspec(dllexport) AddonDefinition_t* GetAddonDef() {
    Def.Signature   = static_cast<uint32_t>(-731905);   // ujemne = addon spoza Raidcore
    Def.APIVersion  = NEXUS_API_VERSION;
    Def.Name        = "DhuumBomb";
    Def.Version     = { 0, 10, 0, 0 };
    Def.Author      = "Guild";
    Def.Description = "Dhuum bomb timer and portal cue.";
    Def.Load        = Load;
    Def.Unload      = Unload;
    Def.Flags       = AF_DisableHotloading;
    Def.Provider    = UP_None;
    return &Def;
}
