#define _CRT_SECURE_NO_WARNINGS
#define NOMINMAX

#include <iostream>
#include <vector>
#include <queue>
#include <string>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <chrono>
#include <thread>
#include <random>
#include <algorithm>
#include <ctime>
#include <cctype>
#include <cstdint>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")
#endif

using namespace std;

enum class Status {
    PENDING,
    COMPLETED,
    FAILED
};

static string statusToString(Status s) {
    switch (s) {
    case Status::COMPLETED: return "COMPLETED";
    case Status::FAILED:    return "FAILED";
    default:                return "PENDING";
    }
}

static Status stringToStatus(const string& s) {
    if (s == "COMPLETED") return Status::COMPLETED;
    if (s == "FAILED")    return Status::FAILED;
    return Status::PENDING;
}

class Prescript {
public:
    string title;
    int durationSeconds;
    Status status;
    string timestamp;

    Prescript(const string& t, int dur, Status st = Status::PENDING, const string& ts = "")
        : title(t), durationSeconds(dur), status(st), timestamp(ts) {
        if (timestamp.empty()) {
            time_t now = time(nullptr);
            char buf[32];
            strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", localtime(&now));
            timestamp = buf;
        }
    }
};

class SoundEngine {
private:
    vector<uint8_t> wavScramble;
    vector<uint8_t> wavTick1;
    vector<uint8_t> wavTick2;
    bool nextIsTick3 = false;

    static uint16_t readU16(const uint8_t* p) {
        return static_cast<uint16_t>(static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8));
    }

    static uint32_t readU32(const uint8_t* p) {
        return static_cast<uint32_t>(p[0]) |
            (static_cast<uint32_t>(p[1]) << 8) |
            (static_cast<uint32_t>(p[2]) << 16) |
            (static_cast<uint32_t>(p[3]) << 24);
    }

    static void writeU16(vector<uint8_t>& out, uint16_t v) {
        out.push_back(static_cast<uint8_t>(v & 0xFF));
        out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    }

    static void writeU32(vector<uint8_t>& out, uint32_t v) {
        out.push_back(static_cast<uint8_t>(v & 0xFF));
        out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
        out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    }

    static bool loadWavAsPcm16(const string& path, vector<uint8_t>& outWav) {
        ifstream f(path, ios::binary);
        if (!f.is_open()) return false;

        vector<uint8_t> raw((istreambuf_iterator<char>(f)), istreambuf_iterator<char>());
        if (raw.size() < 44 || memcmp(raw.data(), "RIFF", 4) != 0 || memcmp(raw.data() + 8, "WAVE", 4) != 0) {
            return false;
        }

        uint16_t audioFormat = 0;
        uint16_t numChannels = 0;
        uint32_t sampleRate = 0;
        uint16_t bitsPerSample = 0;
        size_t dataOffset = 0;
        size_t dataSize = 0;

        size_t pos = 12;
        while (pos + 8 <= raw.size()) {
            const uint8_t* id = raw.data() + pos;
            uint32_t chunkSize = readU32(raw.data() + pos + 4);
            pos += 8;

            size_t avail = raw.size() - pos;
            size_t safeSize = min<size_t>(chunkSize, avail);

            if (memcmp(id, "fmt ", 4) == 0 && safeSize >= 16) {
                audioFormat = readU16(raw.data() + pos);
                numChannels = readU16(raw.data() + pos + 2);
                sampleRate = readU32(raw.data() + pos + 4);
                bitsPerSample = readU16(raw.data() + pos + 14);
                if (audioFormat == 0xFFFE && safeSize >= 40) {
                    audioFormat = readU16(raw.data() + pos + 24);
                }
            }
            else if (memcmp(id, "data", 4) == 0) {
                dataOffset = pos;
                dataSize = safeSize;
            }

            pos += safeSize + (safeSize & 1);
        }

        if (dataOffset == 0 || dataSize == 0 || numChannels == 0 || sampleRate == 0) {
            return false;
        }

        vector<uint8_t> pcm16;
        const uint8_t* src = raw.data() + dataOffset;

        if (audioFormat == 1 && bitsPerSample == 16) {
            pcm16.assign(src, src + dataSize);
        }
        else if (audioFormat == 1 && bitsPerSample == 8) {
            pcm16.reserve(dataSize * 2);
            for (size_t i = 0; i < dataSize; ++i) {
                int16_t s = static_cast<int16_t>((static_cast<int>(src[i]) - 128) << 8);
                writeU16(pcm16, static_cast<uint16_t>(s));
            }
        }
        else if (audioFormat == 1 && bitsPerSample == 24) {
            pcm16.reserve((dataSize / 3) * 2);
            for (size_t i = 0; i + 2 < dataSize; i += 3) {
                pcm16.push_back(src[i + 1]);
                pcm16.push_back(src[i + 2]);
            }
        }
        else if (audioFormat == 1 && bitsPerSample == 32) {
            pcm16.reserve((dataSize / 4) * 2);
            for (size_t i = 0; i + 3 < dataSize; i += 4) {
                pcm16.push_back(src[i + 2]);
                pcm16.push_back(src[i + 3]);
            }
        }
        else if (audioFormat == 3 && bitsPerSample == 32) {
            pcm16.reserve((dataSize / 4) * 2);
            for (size_t i = 0; i + 3 < dataSize; i += 4) {
                float fl = 0.0f;
                memcpy(&fl, src + i, 4);
                fl = max(-1.0f, min(1.0f, fl));
                int16_t s = static_cast<int16_t>(fl * 32767.0f);
                writeU16(pcm16, static_cast<uint16_t>(s));
            }
        }
        else {
            return false;
        }

        uint32_t pcmBytes = static_cast<uint32_t>(pcm16.size());
        uint32_t byteRate = sampleRate * static_cast<uint32_t>(numChannels) * 2u;
        uint16_t blockAlign = static_cast<uint16_t>(static_cast<uint32_t>(numChannels) * 2u);

        outWav.clear();
        outWav.reserve(static_cast<size_t>(44u) + pcm16.size());
        const char* riff = "RIFF"; outWav.insert(outWav.end(), riff, riff + 4);
        writeU32(outWav, 36u + pcmBytes);
        const char* wave = "WAVE"; outWav.insert(outWav.end(), wave, wave + 4);
        const char* fmt = "fmt "; outWav.insert(outWav.end(), fmt, fmt + 4);
        writeU32(outWav, 16u);
        writeU16(outWav, 1u);
        writeU16(outWav, numChannels);
        writeU32(outWav, sampleRate);
        writeU32(outWav, byteRate);
        writeU16(outWav, blockAlign);
        writeU16(outWav, 16u);
        const char* data = "data"; outWav.insert(outWav.end(), data, data + 4);
        writeU32(outWav, pcmBytes);
        outWav.insert(outWav.end(), pcm16.begin(), pcm16.end());

        return true;
    }

    bool playMemoryBuffer(const vector<uint8_t>& buf) const {
#ifdef _WIN32
        if (!buf.empty()) {
            return PlaySoundA(reinterpret_cast<LPCSTR>(buf.data()), NULL, SND_MEMORY | SND_ASYNC | SND_NODEFAULT) != FALSE;
        }
#endif
        return false;
    }

public:
    SoundEngine() {
        loadWavAsPcm16("index_message_1.wav", wavScramble);
        loadWavAsPcm16("index_message_2.wav", wavTick1);
        loadWavAsPcm16("index_message_3.wav", wavTick2);
    }

    void playScramble() {
        if (!playMemoryBuffer(wavScramble)) {
#ifdef _WIN32
            Beep(900, 120);
#endif
        }
    }

    void resetTickCycle() {
        nextIsTick3 = false;
    }

    void playAlternatingTick() {
        const vector<uint8_t>& pick = nextIsTick3 ? wavTick2 : wavTick1;
        nextIsTick3 = !nextIsTick3;
        if (!playMemoryBuffer(pick)) {
#ifdef _WIN32
            Beep(nextIsTick3 ? 1200 : 1450, 30);
#endif
        }
    }

    void stopAll() {
#ifdef _WIN32
        PlaySoundA(NULL, NULL, 0);
#endif
    }
};

class StorageManager {
private:
    string filename;

public:
    StorageManager(const string& file = "history.csv") : filename(file) {}

    void save(const vector<Prescript>& history) const {
        ofstream out(filename);
        if (!out.is_open()) return;
        for (const auto& p : history) {
            out << p.timestamp << ";" << p.title << ";" << p.durationSeconds << ";" << statusToString(p.status) << "\n";
        }
    }

    vector<Prescript> load() const {
        vector<Prescript> history;
        ifstream in(filename);
        if (!in.is_open()) return history;

        string line;
        while (getline(in, line)) {
            if (line.empty()) continue;
            stringstream ss(line);
            string ts, title, durStr, stStr;
            if (getline(ss, ts, ';') && getline(ss, title, ';') &&
                getline(ss, durStr, ';') && getline(ss, stStr, ';')) {
                try {
                    history.emplace_back(title, stoi(durStr), stringToStatus(stStr), ts);
                }
                catch (...) {}
            }
        }
        return history;
    }
};

class PrescriptManager {
private:
    // Hermes prescript timing (ms)
    static constexpr int SCRAMBLE_FILL_STEPS = 10;
    static constexpr int SCRAMBLE_STEP_MS = 30;
    static constexpr int CHAR_LOCK_MS = 22;
    static constexpr int TICK_INTERVAL_MS = 65;

    queue<Prescript> taskQueue;
    vector<Prescript> history;
    mutable SoundEngine sound;
    StorageManager storage;
    mutable mt19937 rng;

    static void clearScreen() {
#ifdef _WIN32
        system("cls");
#endif
    }

    void prescriptRevealLine(const string& text, bool withNewline = true, const string& prefix = "", bool withSound = true) const {
        const string charset = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789#%@&*";
        uniform_int_distribution<size_t> dist(0, charset.size() - 1);

        size_t n = text.size();
        if (n == 0) {
            if (withNewline) cout << "\n";
            return;
        }

        string display(n, ' ');

        // Phase 1: fill random symbols until the end of the line
        if (withSound) sound.playScramble();
        int steps = max(4, min(SCRAMBLE_FILL_STEPS, static_cast<int>(n)));
        for (int step = 1; step <= steps; ++step) {
            size_t visible = (n * static_cast<size_t>(step) + static_cast<size_t>(steps) - 1)
                / static_cast<size_t>(steps);
            if (visible > n) visible = n;

            for (size_t i = 0; i < visible; ++i) {
                display[i] = (text[i] == ' ') ? ' ' : charset[dist(rng)];
            }
            cout << "\r" << prefix << display.substr(0, visible) << flush;
            this_thread::sleep_for(chrono::milliseconds(SCRAMBLE_STEP_MS));
        }

        if (withSound) {
            sound.stopAll();
            this_thread::sleep_for(chrono::milliseconds(15));
        }

        size_t lastNonSpace = n;
        for (size_t i = n; i-- > 0; ) {
            if (text[i] != ' ') {
                lastNonSpace = i;
                break;
            }
        }

        // Phase 2: fast left-to-right letter lock-in
        if (withSound) sound.resetTickCycle();
        auto lastTickTime = chrono::steady_clock::now() - chrono::milliseconds(TICK_INTERVAL_MS);

        for (size_t i = 0; i < n; ++i) {
            display[i] = text[i];
            for (size_t j = i + 1; j < n; ++j) {
                if (text[j] != ' ') {
                    display[j] = charset[dist(rng)];
                }
            }

            cout << "\r" << prefix << display << flush;

            if (text[i] != ' ') {
                if (withSound) {
                    auto now = chrono::steady_clock::now();
                    auto elapsed = chrono::duration_cast<chrono::milliseconds>(now - lastTickTime).count();
                    if (elapsed >= TICK_INTERVAL_MS || i == lastNonSpace) {
                        sound.playAlternatingTick();
                        lastTickTime = now;
                    }
                }
                this_thread::sleep_for(chrono::milliseconds(CHAR_LOCK_MS));
            }
        }

        if (withNewline) {
            cout << "\n";
        }
    }

    static void blinkLine(const string& text, const string& prefix, int times = 3, int intervalMs = TICK_INTERVAL_MS) {
        string blank(text.size(), ' ');
        for (int i = 0; i < times; ++i) {
            this_thread::sleep_for(chrono::milliseconds(intervalMs));
            cout << "\r" << prefix << blank << flush;
            this_thread::sleep_for(chrono::milliseconds(intervalMs));
            cout << "\r" << prefix << text << flush;
        }
    }

    void prescriptBanner(const string& header, const string& body = "") const {
        cout << "\n============================================\n";
        prescriptRevealLine(header, true, "  ");
        if (!body.empty()) {
            cout << "--------------------------------------------\n";
            prescriptRevealLine(body, true, "  ");
        }
        cout << "============================================\n";
    }

    void runCountdown(int seconds) const {
        for (int rem = seconds; rem >= 0; --rem) {
            int m = rem / 60;
            int s = rem % 60;
            cout << "\r  Time remaining: "
                << setw(2) << setfill('0') << m << ":"
                << setw(2) << setfill('0') << s << "   " << flush;
            if (rem > 0) {
                this_thread::sleep_for(chrono::seconds(1));
            }
        }
        cout << "\n";
    }

public:
    PrescriptManager() : rng(random_device{}()) {
        history = storage.load();
    }

    void addPrescript() {
        clearScreen();
        prescriptBanner("[ REGISTER NEW PRESCRIPT ]");

        string title;
        int seconds;

        cout << "\n";
        prescriptRevealLine("Enter prescript task name: ", false, "");
        getline(cin >> ws, title);

        prescriptRevealLine("Enter duration in seconds (e.g. 5 for test): ", false, "");
        while (!(cin >> seconds) || seconds <= 0) {
            cin.clear();
            cin.ignore(10000, '\n');
            prescriptRevealLine("Error! Enter a positive integer: ", false, "");
        }

        taskQueue.emplace(title, seconds);
        cout << "\n";
        prescriptRevealLine("QUEUED: " + title + " (" + to_string(seconds) + "s) | Total: " + to_string(taskQueue.size()), true, "> ");
    }

    void startQueue() {
        clearScreen();
        if (taskQueue.empty()) {
            prescriptBanner("[ QUEUE EMPTY ]", "Add at least one prescript first.");
            return;
        }

        while (!taskQueue.empty()) {
            Prescript current = taskQueue.front();
            taskQueue.pop();

            clearScreen();
            prescriptBanner("[ INDEX PRESCRIPT RECEIVED ]", current.title);
            runCountdown(current.durationSeconds);

            cout << "\n";
            prescriptRevealLine("Time is up! Prescript completed? [Y/N]: ", false, "  ");

            char choice;
            cin >> choice;
            choice = static_cast<char>(toupper(static_cast<unsigned char>(choice)));

            if (choice == 'Y') {
                current.status = Status::COMPLETED;
                history.push_back(current);
                storage.save(history);
                cout << "\n";
                prescriptRevealLine("[ PRESCRIPT COMPLETED ]", true, "  ");
                this_thread::sleep_for(chrono::milliseconds(350));
            }
            else {
                current.status = Status::FAILED;
                history.push_back(current);
                storage.save(history);
                cout << "\n";
                const string failMsg = ">>> PRESCRIPT FAILED <<<";
                prescriptRevealLine(failMsg, false, "  ", true);
                blinkLine(failMsg, "  ", 3, TICK_INTERVAL_MS);
                cout << "\n";
                break;
            }
        }
    }

    void showStatistics() const {
        clearScreen();
        prescriptBanner("[ PRODUCTIVITY REPORT ]");

        if (history.empty()) {
            cout << "\n";
            prescriptRevealLine("History is empty - no statistics yet.", true, "  ");
            return;
        }

        int total = static_cast<int>(history.size());
        int completed = 0;
        int failed = 0;
        int totalProductiveSec = 0;

        for (const auto& p : history) {
            if (p.status == Status::COMPLETED) {
                completed++;
                totalProductiveSec += p.durationSeconds;
            }
            else if (p.status == Status::FAILED) {
                failed++;
            }
        }

        double rate = (total > 0) ? (100.0 * completed / total) : 0.0;
        double avgSec = (completed > 0) ? (static_cast<double>(totalProductiveSec) / completed) : 0.0;

        ostringstream sRate, sAvg;
        sRate << fixed << setprecision(1) << rate << "%";
        sAvg << fixed << setprecision(1) << avgSec << " sec";

        cout << "\n";
        prescriptRevealLine("Total prescripts: " + to_string(total) + " | Done: " + to_string(completed) + " | Failed: " + to_string(failed), true, "  ");
        prescriptRevealLine("Completion rate:  " + sRate.str(), true, "  ");
        prescriptRevealLine("Productive time:  " + to_string(totalProductiveSec) + " sec (avg " + sAvg.str() + ")", true, "  ");
        cout << "============================================\n";
    }

    void searchHistory() const {
        clearScreen();
        prescriptBanner("[ ARCHIVE SEARCH ]");

        if (history.empty()) {
            cout << "\n";
            prescriptRevealLine("History is empty.", true, "  ");
            return;
        }

        string query;
        cout << "\n";
        prescriptRevealLine("Enter keyword to search (or ALL): ", false, "");
        getline(cin >> ws, query);

        cout << "\n";
        int found = 0;
        for (const auto& p : history) {
            if (query == "ALL" || p.title.find(query) != string::npos) {
                string line = "[" + p.timestamp + "] " + p.title + " (" + to_string(p.durationSeconds) + "s) -> " + statusToString(p.status);
                prescriptRevealLine(line, true, "  ");
                found++;
            }
        }
        if (found == 0) {
            prescriptRevealLine("No matching prescripts found.", true, "  ");
        }
    }

    void shutdownMessage() const {
        clearScreen();
        prescriptBanner("[ TERMINAL SHUTDOWN ]");
    }
};

int main() {
    PrescriptManager manager;
    int choice = -1;

    while (choice != 0) {
        cout << "\n=== PRESCRIPT TIMER (KV-41) ===\n";
        cout << "1. Add prescript to queue\n";
        cout << "2. Start prescript queue\n";
        cout << "3. Show statistics\n";
        cout << "4. Search history\n";
        cout << "0. Exit\n";
        cout << "Select option: ";

        if (!(cin >> choice)) {
            cin.clear();
            cin.ignore(10000, '\n');
            continue;
        }

        switch (choice) {
        case 1: manager.addPrescript(); break;
        case 2: manager.startQueue(); break;
        case 3: manager.showStatistics(); break;
        case 4: manager.searchHistory(); break;
        case 0: manager.shutdownMessage(); break;
        default: cout << "Invalid menu option.\n"; break;
        }
    }

    return 0;
}