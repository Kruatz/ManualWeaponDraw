// Manual Weapon Draw (DAOManualDraw): una tecla (Z por defecto, cambiable en Opciones > Controles) que saca o guarda el arma
// del personaje controlado fuera de combate, y la deja como esté.
//
// Cómo (DAOLib dev/ANIMATION.md, "Drawing and sheathing weapons"):
// - El dato de combate de la criatura ([criatura+0xC60]) tiene en +0xA el campo WeaponsDrawn de su plantilla
//   (los guardias que siempre llevan el arma en la mano). Con él puesto:
//   * al salir de combate el motor no guarda el arma (0x006ABBF0, caso 2);
//   * la comprobación en reposo (0x006AB6E0 -> 0x006A8580) lleva el arma al estado de ese campo, así que
//     ya no la vuelve a envainar sola.
// - Para que el cambio se vea al momento, se pone en cola CommandUnsheatheWeapons / CommandSheatheWeapons, el
//   mismo comando de los scripts del juego (tipo 39, con sus animaciones y sonidos).
// - Al cerrar el inventario (u otra pantalla) el modelo se reconstruye con las armas en la espalda aunque el
//   personaje siga "desenvainado", y al moverse las volvía a sacar (visto en el juego 2026-12-12). Cuando el
//   jugador recupera el control se llama a CCCreature::RecheckWeaponsDrawn(instant 1, force 1) (ID 14606,
//   0x006A8580, thiscall, ret 8; leído en el exe): con WeaponsDrawn puesto llama a SetCombatTrees(1) y a los
//   eventos EquipR/EquipL, el arma en la mano sin animación, como el motor hace al cargar a un guardia.
// - El campo no se guarda en la partida: el plugin guarda las etiquetas de quien lo tenía en su archivo de la
//   partida (dao/Saves.h) y lo vuelve a poner al cargar.
// - En combate el campo se pone al personaje controlado, así que al acabar se queda con el arma en la mano
//   (los compañeros la guardan como siempre); Z durante el combate lo quita.
// CCCreature no está entre las clases con otra disposición en EA (DAOLib dev/BUILDS.md).

#include "dao/ClientExoApp.h"
#include "dao/Frame.h"
#include "dao/GameModes.h"
#include "dao/Input.h"
#include "dao/Log.h"
#include "dao/Module.h"
#include "dao/Party.h"
#include "dao/Plugin.h"
#include "dao/Saves.h"
#include "dao/generated/ScriptApi.h"

#include <spdlog/spdlog.h>
#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace
{

constexpr std::size_t kCreature_CombatData = 0xC60; // puntero al dato de combate
constexpr std::size_t kCombat_WeaponsDrawn = 0xA;   // byte: WeaponsDrawn de la plantilla
constexpr std::uint32_t kRecheckId = 14606;         // CCCreature::RecheckWeaponsDrawn, GOG 0x006A8580
constexpr std::uintptr_t kRecheckGog = 0x006A8580;
constexpr char kSaveName[] = "DAOManualDraw";
constexpr char kOldSaveName[] = "DAODesenvainar"; // nombre de las versiones de prueba

using RecheckFn = bool(__thiscall *)(void *creature, bool instant, bool force);
RecheckFn g_recheck = nullptr;

// Quién tiene el arma fija: id -> etiqueta (la etiqueta es lo que se guarda en la partida).
std::map<dao::ObjectId, std::wstring> g_fixed;
std::map<std::wstring, int> g_pendingTags; // etiquetas leídas de la partida, aún por aplicar
std::vector<int> g_reapplyIn;              // cuentas atrás (fotogramas) para volver a poner las armas en la mano
std::map<dao::ObjectId, std::int32_t> g_weaponSet; // juego de armas visto por última vez, por personaje fijo
int g_pendingTries = 0;

// Combate: el personaje controlado lleva el campo puesto mientras dure, para que al acabar no guarde el arma
// (0x006ABBF0 lo mira al salir de combate). g_auto = a quién se lo puso el plugin en este combate;
// g_optOut = a quién el jugador se lo quitó con Z durante el combate (no se le vuelve a poner).
bool g_inCombat = false;
std::set<dao::ObjectId> g_auto;
std::set<dao::ObjectId> g_optOut;

bool Readable(const void *p, std::size_t size)
{
    MEMORY_BASIC_INFORMATION mbi{};
    if (p == nullptr || VirtualQuery(p, &mbi, sizeof mbi) == 0 || mbi.State != MEM_COMMIT)
        return false;
    constexpr DWORD kOk = PAGE_READWRITE | PAGE_EXECUTE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY;
    if ((mbi.Protect & kOk) == 0 || (mbi.Protect & PAGE_GUARD) != 0)
        return false;
    const auto end = static_cast<const std::byte *>(mbi.BaseAddress) + mbi.RegionSize;
    return static_cast<const std::byte *>(p) + size <= end;
}

std::byte *Creature(dao::ObjectId id)
{
    auto *app = dao::CClientExoApp::Get();
    return app ? reinterpret_cast<std::byte *>(app->GetCreatureById(id)) : nullptr;
}

std::byte *CombatData(std::byte *creature)
{
    if (creature == nullptr || !Readable(creature + kCreature_CombatData, sizeof(void *)))
        return nullptr;
    std::byte *combat = *reinterpret_cast<std::byte **>(creature + kCreature_CombatData);
    return Readable(combat, kCombat_WeaponsDrawn + 1) ? combat : nullptr;
}

void Queue(dao::ObjectId id, const dao::script::OwnedCommand &command)
{
    if (command)
        dao::script::api::AddCommand(id, *command.get());
    else
        spdlog::warn("[ManualDraw] the game did not create the command");
}

// Pone el campo y lleva el arma a la mano al instante, sin animación.
bool FixInHand(dao::ObjectId id)
{
    std::byte *creature = Creature(id);
    std::byte *combat = CombatData(creature);
    if (combat == nullptr)
        return false;
    combat[kCombat_WeaponsDrawn] = std::byte{1};
    if (g_recheck != nullptr)
        g_recheck(creature, true, true);
    return true;
}

void Toggle()
{
    namespace api = dao::script::api;
    const dao::ObjectId id = dao::party::Controlled();
    if (id == dao::kInvalidObject)
        return;
    std::byte *combat = CombatData(Creature(id));
    if (combat == nullptr)
    {
        spdlog::warn("[ManualDraw] the controlled character has no combat data");
        return;
    }

    auto &keep = combat[kCombat_WeaponsDrawn];
    const bool drawn = api::GetWeaponsUnsheathedStatus(id) != 0;
    const bool inCombat = api::GetCombatState(id) != 0;

    if (keep != std::byte{0})
    {
        keep = std::byte{0};
        g_fixed.erase(id);
        if (g_auto.erase(id) != 0 || g_inCombat)
            g_optOut.insert(id);
        g_weaponSet.erase(id);
        if (!inCombat && drawn)
            Queue(id, api::CommandSheatheWeapons());
        spdlog::info("[ManualDraw] sheathe (drawn {}, in combat {})", drawn, inCombat);
    }
    else
    {
        keep = std::byte{1};
        g_fixed[id] = api::GetTag(id);
        g_optOut.erase(id);
        if (!drawn)
            Queue(id, api::CommandUnsheatheWeapons());
        spdlog::info("[ManualDraw] draw (drawn {}, in combat {})", drawn, inCombat);
    }
}

void ReapplyAll()
{
    for (auto it = g_fixed.begin(); it != g_fixed.end();)
    {
        std::byte *combat = CombatData(Creature(it->first));
        if (combat == nullptr)
        {
            ++it; // en otra zona o fuera del grupo: se queda en la lista
            continue;
        }
        if (combat[kCombat_WeaponsDrawn] == std::byte{0})
        {
            // otro (un script) lo quitó: respetarlo
            it = g_fixed.erase(it);
            continue;
        }
        FixInHand(it->first);
        ++it;
    }
}

void ApplyPending()
{
    for (auto it = g_pendingTags.begin(); it != g_pendingTags.end();)
    {
        const dao::ObjectId id = dao::script::api::GetObjectByTag(it->first);
        if (id != dao::kInvalidObject && FixInHand(id))
        {
            g_fixed[id] = it->first;
            spdlog::info("[ManualDraw] weapon back in hand after loading");
            it = g_pendingTags.erase(it);
        }
        else
            ++it;
    }
}

std::string Narrow(const std::wstring &w)
{
    if (w.empty())
        return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring Widen(const std::string &s)
{
    if (s.empty())
        return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

void ScheduleReapply()
{
    g_reapplyIn.push_back(2);  // casi al momento
    g_reapplyIn.push_back(60); // ~1 s, por si la animación del cambio aún no había acabado
}

void SetFlag(dao::ObjectId id, bool on)
{
    if (std::byte *combat = CombatData(Creature(id)))
        combat[kCombat_WeaponsDrawn] = on ? std::byte{1} : std::byte{0};
}

// En combate: el campo sigue al personaje controlado (si cambias de personaje, pasa al nuevo).
void KeepControlledDrawn()
{
    const dao::ObjectId now = dao::party::Controlled();
    for (auto it = g_auto.begin(); it != g_auto.end();)
    {
        if (*it != now)
        {
            SetFlag(*it, false);
            it = g_auto.erase(it);
        }
        else
            ++it;
    }
    if (now != dao::kInvalidObject && !g_fixed.contains(now) && !g_optOut.contains(now) && !g_auto.contains(now))
    {
        SetFlag(now, true);
        g_auto.insert(now);
    }
}

void OnModeChanged(dao::GameMode before, dao::GameMode now)
{
    if (now == dao::GameMode::Combat)
    {
        g_inCombat = true;
        return;
    }
    if (before != dao::GameMode::Combat || !g_inCombat)
        return;
    g_inCombat = false;
    // El combate acabó: quien llevaba el campo puesto por el plugin queda con el arma fija, como tras pulsar Z.
    for (const dao::ObjectId id : g_auto)
    {
        const std::byte *combat = CombatData(Creature(id));
        if (combat != nullptr && combat[kCombat_WeaponsDrawn] != std::byte{0})
        {
            g_fixed[id] = dao::script::api::GetTag(id);
            spdlog::info("[ManualDraw] combat over: the weapon stays in hand");
        }
    }
    g_auto.clear();
    g_optOut.clear();
}

void OnFrame()
{
    if (g_inCombat)
        KeepControlledDrawn();
    if (!g_pendingTags.empty() && g_pendingTries > 0)
    {
        --g_pendingTries;
        ApplyPending();
        if (g_pendingTries == 0 && !g_pendingTags.empty())
        {
            spdlog::warn("[ManualDraw] {} characters from the save not found", g_pendingTags.size());
            g_pendingTags.clear();
        }
    }
    // Al cambiar de juego de armas, las nuevas salen en la espalda hasta moverse (visto 2026-12-12).
    for (const auto &[id, tag] : g_fixed)
    {
        const std::int32_t set = dao::script::api::GetActiveWeaponSet(id);
        auto [it, added] = g_weaponSet.try_emplace(id, set);
        if (!added && it->second != set)
        {
            it->second = set;
            ScheduleReapply();
        }
    }
    bool due = false;
    for (auto it = g_reapplyIn.begin(); it != g_reapplyIn.end();)
    {
        if (--*it <= 0)
        {
            due = true;
            it = g_reapplyIn.erase(it);
        }
        else
            ++it;
    }
    if (due)
        ReapplyAll();
}

void LoadRecheck()
{
    const auto id = static_cast<dao::AddressId>(kRecheckId);
    const auto entry = dao::Module::Find(id);
    const std::uintptr_t real = dao::Module::Address(id);
    if (real == 0 || !entry || entry->changed || dao::Module::Preferred(id) != kRecheckGog)
    {
        spdlog::warn("[ManualDraw] RecheckWeaponsDrawn not found for this game version: after closing a menu the "
                     "weapon may show on the back until the character moves");
        return;
    }
    g_recheck = reinterpret_cast<RecheckFn>(real);
}

} // namespace

extern "C" __declspec(dllexport) bool __cdecl DAOLib_Load(const dao::LoaderInfo *info)
{
    dao::OpenLog("DAOManualDraw");
    if (info == nullptr || info->apiVersion != dao::kPluginApiVersion || !info->knownExecutable)
    {
        spdlog::error("[ManualDraw] different loader API or unknown executable: not loading");
        return false;
    }
    LoadRecheck();

    const bool ok = dao::input::RegisterAction(
        {.name = L"ManualDrawToggle", .label = L"Draw / sheathe weapon", .key = dao::input::Key::Z}, [] {
            Toggle();
        });

    // Al recuperar el control (menú cerrado, diálogo o escena acabados, partida cargada) el modelo puede
    // haberse reconstruido con el arma en la espalda. Se espera unos fotogramas para ir detrás de quien lo
    // reconstruya (DAOTransmog lo hace al cerrar el inventario).
    dao::modes::OnInputBack([] { g_reapplyIn.push_back(5); });
    dao::OnFrame(OnFrame);
    dao::modes::OnModeChanged(OnModeChanged);

    dao::saves::OnSaved([](const dao::saves::Slot &save) {
        std::string data = "1\n"; // versión del formato
        for (const auto &[id, tag] : g_fixed)
            if (!tag.empty())
                data += Narrow(tag) + "\n";
        save.Write(kSaveName, data);
    });
    dao::saves::OnGameLoaded([](const std::optional<dao::saves::Slot> &save) {
        g_fixed.clear();
        g_weaponSet.clear();
        g_auto.clear();
        g_optOut.clear();
        g_inCombat = false;
        g_pendingTags.clear();
        auto data = save ? save->Read(kSaveName) : std::nullopt;
        if (!data && save)
            data = save->Read(kOldSaveName);
        if (!data)
            return;
        std::istringstream in(*data);
        std::string line;
        std::getline(in, line); // versión
        while (std::getline(in, line))
            if (!line.empty())
                g_pendingTags[Widen(line)] = 0;
        g_pendingTries = 600; // ~10 s de fotogramas para que aparezcan los personajes
    });

    spdlog::info("[ManualDraw] loaded {}; key {}, recheck {}", "1.0.0", ok ? "registered" : "NOT registered",
                 g_recheck ? "found" : "missing");
    return ok;
}
