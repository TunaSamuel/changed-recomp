// Playtest tools shared by the windowed client: JSONL input recording and
// replay, and the F8 bug report writer.
#pragma once

#include <cstdint>
#include <deque>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace game {
struct Game;
}

namespace playtest {

// Gameplay actions recorded by frame: Action::Up .. Action::ButtonR (13).
constexpr int kGameplayActionCount = 13;

struct InputMasks {
    uint32_t down = 0;
    uint32_t pressed = 0;
    bool any() const { return down != 0 || pressed != 0; }
};

std::string jsonQuote(const std::string &s);
std::string maskText(uint32_t mask);

struct RecordHeader {
    unsigned seed = 12345;
    bool directStart = false;
    int mapId = -1, x = -1, y = -1;
    int saveSlot = -1;
    int saveCount = 0;
    std::string saveDir;
    std::string playerName;
    int guideMode = -1;
};

class Recorder {
public:
    bool open(const std::string &path, std::string &error);
    std::ostream &stream() { return out_; }
    void writeHeader(const RecordHeader &header);
    void writeInput(long long step, int frame, const InputMasks &masks);
    void writeScene(long long step, int frame, const std::string &action, int slot);
    void writeEnd(long long steps, int frames);
    void flush();
    void close();

private:
    std::ofstream out_;
};

struct ReplayHeader {
    int version = 0;
    unsigned seed = 12345;
    bool directStart = false;
    bool titleStart = false;
    int mapId = -1, x = -1, y = -1;
    int saveSlot = -1;
    std::string saveDir;
    std::string playerName;
    int guideMode = -1;
};

struct ReplayData {
    ReplayHeader header;
    std::map<long long, InputMasks> inputs;
    long long endSteps = -1;
    int endFrames = -1;
    // Trace and scene lines (map/cmd/text/choice/script/state/scene) stored in
    // the recording, in order. The replay verifier compares a new run with
    // these lines.
    std::vector<std::string> traceLines;
    InputMasks at(long long step) const;
};

// Reads a recording file. Input lines drive the replay; trace lines are kept
// in traceLines for --replay --verify.
bool loadReplay(const std::string &path, ReplayData &out, std::string &error);

// Formats one scene line, exactly as the recorder writes it (used by the
// recorder and by the replay verifier's scene lines).
std::string sceneLine(long long step, int frame, const std::string &action, int slot);

struct ReplayVerifyResult {
    bool ok = false;
    long long matched = 0;   // trace lines that matched before a difference
    std::string report;      // one line on success, or the first difference
};

// Compares the trace lines and end state produced by a replay run with the
// trace lines, recording_end steps and frames stored in the recording. The
// report names the first difference: a changed line, a missing or extra line,
// or a step or frame count mismatch.
ReplayVerifyResult verifyReplayTrace(const ReplayData &recording,
                                     const std::string &actualTrace, long long steps,
                                     int frames);

struct InputHistoryEntry {
    long long step = 0;
    int frame = 0;
    InputMasks masks;
};

class InputHistory {
public:
    void add(long long step, int frame, const InputMasks &masks);
    const std::deque<InputHistoryEntry> &entries() const { return entries_; }
    void clear() { entries_.clear(); }

private:
    std::deque<InputHistoryEntry> entries_;
    static constexpr size_t kLimit = 80;
};

struct ReportContext {
    std::string dataDir, assetDir, saveDir, configPath;
    std::string screen;
    std::string recordPath, replayPath;
    long long step = 0;
    int uiFrame = 0;
};

bool writeBugReport(const std::string &path, const game::Game &g, const ReportContext &ctx,
                    const InputHistory &history, std::string &error);

} // namespace playtest
