// Archipelago logic for the Geometry Dash mod: slot config, unlock rules, traps, save data and the
// network protocol. Plain C++17 with no Geode or Windows code, so it is unit-tested on its own.
// The Geode layer feeds it websocket text and game events, and acts on what it returns.
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "json.hpp"

namespace apgd {

constexpr const char* GAME = "Geometry Dash";
constexpr int CLIENT_GOAL = 30;

std::string modeLabel(const std::string& mode);               // "ufo" -> "UFO"
std::string lower(std::string s);

struct Level {
    int idx = 0;
    std::string name;
    std::vector<std::string> modes;     // non-cube gamemodes the level uses
    int gate = 0;                       // secret coins needed first (with coin locks)
    std::string tier = "main";          // main | easy_demon | medium_demon | hard_demon | gauntlet
    std::string kind = "level";         // level | gauntlet
    int keys = 0;                       // Gauntlet Keys needed
    bool needsUnlock = false;
    int64_t locId = 0;
    std::vector<int64_t> coinIds;
    int64_t gdId = 0;                   // online level ID (demons); 0 = match by name (old slot data)
};

struct ItemInfo {
    std::string kind;                   // mode | unlock | key | trap
    std::string mode, name, text;
    int idx = -1;
};

struct SlotConfig {
    int goalCount = 0;
    bool includeCoins = true;
    bool coinLocks = false;
    bool levelUnlocks = true;
    int keysRequired = 0;
    bool deathLink = false;
    int deathLinkAmnesty = 0;           // deaths you may take before one is sent out
    std::vector<Level> levels;
    std::map<int64_t, ItemInfo> items;

    static SlotConfig fromJson(const Json& slotData);         // throws std::runtime_error when unusable
    const Level* level(int idx) const;
};

// What the player owns, worked out from the received item list.
struct Held {
    std::set<std::string> modes;
    std::set<int> unlocks;
    std::set<int> keyIdxs;
    int keys = 0;
    int orbs = 0;
    static Held from(const SlotConfig& cfg, const std::vector<int64_t>& received);
};

// Everything saved per (seed, slot).
struct RunState {
    std::set<int> completed;            // level idx
    std::set<std::string> coins;        // "idx:n"
    bool goalSent = false;
    size_t itemsSeen = 0;               // received items already processed for traps
    int noPractice = 0, mute = 0, randomLevel = 0, handsUp = 0;   // traps waiting for the next attempt
    int forcedLevel = -1;               // Random Level Trap: must attempt this level next
    int handsUpLevel = -1;              // Hands Up Trap: level being attempted under the trap
    int blockedLevel = -1;              // Hands Up Trap: can't re-enter until another level is beaten
    std::map<int, std::set<int64_t>> gauntletBeaten;   // gauntlet idx -> GD level IDs beaten while it was unlocked
    std::map<int, int> gauntletSize;                    // gauntlet idx -> how many levels it has

    Json toJson() const;
    static RunState fromJson(const Json& j);
};

struct Notice {
    enum class Kind { Item, Trap, Info, Error, Goal };
    Kind kind;
    std::string text;
};

// Traps that apply to the attempt the player just started.
struct AttemptRules {
    bool noPractice = false;
    bool mute = false;
};

class Session {
public:
    // The Geode layer plugs these in: where to keep save data, and a random number source for traps.
    std::function<std::string(const std::string& key)> loadState;
    std::function<void(const std::string& key, const std::string& text)> saveState;
    std::function<uint32_t()> random;

    std::string slotName, password, seed, uuid = "geometry-dash-mod";
    bool connected = false;
    bool hasConfig = false;
    SlotConfig cfg;
    RunState state;
    std::vector<int64_t> received;
    std::set<int64_t> checked;
    std::map<int, std::string> players;
    int mySlot = -1;
    std::string lastItem;

    // --- network -------------------------------------------------------------------------------
    void onSocketOpen();                                      // resets per-connection state
    void onSocketClosed();
    void onMessage(const std::string& text);                  // one websocket message (a JSON array)
    std::vector<std::string> takeOutgoing();                  // messages to send, in order
    std::vector<Notice> takeNotices();

    // --- game events ---------------------------------------------------------------------------
    const Level* matchMainLevel(int gdLevelId) const;         // official levels: GD id == idx (1..22)
    // online demons: by level ID; slot data without IDs falls back to the name of a rated level
    const Level* matchOnlineLevel(int64_t gdLevelId, const std::string& name, int stars) const;
    std::string playBlock(int idx) const;                     // "" = may enter, else why not (locks + traps)
    std::string lockReason(const Level& lv) const;            // items / keys / coins only
    AttemptRules attemptStart(int idx);                       // entering a level
    void attemptEnd(int idx, bool completed);                 // leaving it (or finishing it)
    bool modeAllowed(int idx, const std::string& mode) const; // touching a gamemode portal
    bool reportLevel(int idx, std::string* why = nullptr);    // beat a level
    bool reportCoin(int idx, int n);                          // collected coin n (1-3) and finished
    // Beat an online level that has only `coinsInLevel` coins: its coin checks past that count
    // can't be collected, so they are sent now. Returns how many were sent.
    int reportMissingCoins(int idx, int coinsInLevel);

    // --- DeathLink (only when the seed turned it on) ---------------------------------------------
    // A death in an Archipelago level. Every (amnesty + 1)th one is sent out; true when it was sent.
    bool playerDied(const std::string& levelName);
    // A death from another player, waiting to be applied (cause filled in). Clears it.
    bool takeIncomingDeath(std::string* cause = nullptr);
    int deathsUntilLink() const { return cfg.deathLinkAmnesty - m_deathCount; }
    std::function<double()> now;                              // seconds since the epoch, for Bounce packets
    bool reportGauntlet(int idx, std::string* why = nullptr); // manual backup: finished every level of a gauntlet

    // --- gauntlets, tracked automatically -------------------------------------------------------
    int gauntletIdx(const std::string& shortName) const;      // "Fire" -> idx of "Fire Gauntlet" (-1 if not in seed)
    std::string gauntletBlock(int gIdx) const;                // "" = its levels may be played now
    // A level of that gauntlet was beaten. Counts only while the gauntlet is unlocked; when every level
    // is beaten the gauntlet check is sent. Returns how many of its levels are beaten (-1 = locked).
    int gauntletLevelBeaten(int gIdx, int64_t gdLevelId, const std::vector<int64_t>& gauntletLevelIds);
    // Opening the gauntlet: remembers its size and sends the check if all levels were already beaten.
    int gauntletOpened(int gIdx, const std::vector<int64_t>& gauntletLevelIds);

    // --- display -------------------------------------------------------------------------------
    Held held() const { return Held::from(cfg, received); }
    int coinsTotal() const { return static_cast<int>(state.coins.size()); }
    int levelsDone() const;
    bool goalComplete() const;
    std::string statusLine() const;
    std::string itemLabel(int64_t itemId) const;

private:
    void send(Json packet);
    void notify(Notice::Kind kind, std::string text);
    void evaluate();
    void save();
    void processNewItems();
    void pickForcedLevel();
    std::string stateKey() const { return seed + "__" + slotName; }

    std::vector<std::string> m_out;
    std::vector<Notice> m_notices;
    int m_deathCount = 0;
    bool m_incomingDeath = false;
    std::string m_incomingCause;
    double m_lastDeathSent = -1;
};

}  // namespace apgd
