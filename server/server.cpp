// NightWatch PSX — выделенный сервер (Windows / Linux). TCP, текстовый протокол.
// Запуск:  NightWatch_Server.exe [порт] [пароль]      (по умолчанию порт 7777, без пароля)
// Настройки также читаются из server.cfg:  port=7777  password=секрет  max=12
// Сервер хранит общий seed мира кубов и все правки блоков в server_world.dat.
#include "../src/sock.h"
#include "../src/autonet.h"
#include "../src/serverlist.h"
#ifdef NW_EMBED
  #include "../src/hostsrv.h"
#endif
#ifdef _WIN32
  #include <windows.h>
  typedef HANDLE thr_t;
  struct ThrArg { void (*fn)(int); int a; };
  static DWORD WINAPI thrTramp(LPVOID p) { ThrArg t = *(ThrArg*)p; delete (ThrArg*)p; t.fn(t.a); return 0; }
  static thr_t spawn(void (*fn)(int), int a) { return CreateThread(0, 0, thrTramp, new ThrArg{ fn, a }, 0, 0); }
  static void joinThr(thr_t h) { WaitForSingleObject(h, INFINITE); CloseHandle(h); }
#else
  #include <pthread.h>
  typedef pthread_t thr_t;
  struct ThrArg { void (*fn)(int); int a; };
  static void* thrTramp(void* p) { ThrArg t = *(ThrArg*)p; delete (ThrArg*)p; t.fn(t.a); return nullptr; }
  static thr_t spawn(void (*fn)(int), int a) { pthread_t h; pthread_create(&h, nullptr, thrTramp, new ThrArg{ fn, a }); return h; }
  static void joinThr(thr_t h) { pthread_join(h, nullptr); }
#endif
#include <cctype>
#include <chrono>
#include <csignal>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <string>
#include <vector>

static const int MW = 128, MD = 128, MH = 64;   // размеры мира кубов (как в игре)
static volatile bool running = true;
static void onSig(int) { running = false; }

static double now() { using namespace std::chrono; return duration_cast<duration<double>>(steady_clock::now().time_since_epoch()).count(); }
static std::string stamp() { char b[32]; time_t t = time(0); struct tm* m = localtime(&t); strftime(b, sizeof b, "%H:%M:%S", m); return b; }
#define LOG(...) do { printf("[%s] ", stamp().c_str()); printf(__VA_ARGS__); printf("\n"); fflush(stdout); } while (0)

struct Client {
    sock_t s = BAD_SOCK; std::string rx, tx; int id = 0; std::string name; bool ok = false, dead = false;
    double lastRx = 0, lastChat = 0, winT = 0, hitT = 0, killT = 0; int winN = 0, hitN = 0; std::string ip;
    int key = -1; float x = 0, y = 0, z = 0, yaw = 0, pitch = 0; int flags = 0; bool hasPos = false;
};

static std::vector<Client*> clients;
static std::map<int, int> edits;              // индекс блока -> тип
static unsigned worldSeed = 0; static bool dirty = false; static double lastSave = 0;
static std::string password, g_srvName; static int maxPlayers = 50;
static char g_addr[96], g_info[600], g_err[160]; static volatile int g_listening = 0, g_accessDone = 0, g_opened = 0; static autonet::Upnp g_upnp; static int nextId = 1;

static int eKey(int x, int y, int z) { return (y * MD + z) * MW + x; }

static std::string worldFile() {
    std::string n; for (unsigned char ch : g_srvName) n += (isalnum(ch) || ch == '_' || ch == '-' || ch >= 128) ? (char)ch : '_';
    return "world_" + (n.empty() ? std::string("Mir") : n) + ".dat";
}
static void saveWorld() {
    std::string tmp = "server_world.tmp";
    FILE* f = fopen(tmp.c_str(), "w"); if (!f) return;
    fprintf(f, "SEED %u\n", worldSeed);
    for (auto& e : edits) { int k = e.first; int x = k % MW, z = (k / MW) % MD, y = k / (MW * MD); fprintf(f, "BLK %d %d %d %d\n", x, y, z, e.second); }
    fclose(f); std::string wf = worldFile(); remove(wf.c_str()); rename(tmp.c_str(), wf.c_str()); dirty = false;
}
static void loadWorld() {
    FILE* f = fopen(worldFile().c_str(), "r"); if (!f) f = fopen("server_world.dat", "r");   // старый файл мира подхватываем
    if (f) {
        char line[128];
        while (fgets(line, sizeof line, f)) {
            unsigned sd; int x, y, z, b;
            if (sscanf(line, "SEED %u", &sd) == 1) worldSeed = sd;
            else if (sscanf(line, "BLK %d %d %d %d", &x, &y, &z, &b) == 4 && x >= 0 && x < MW && z >= 0 && z < MD && y >= 0 && y < MH) edits[eKey(x, y, z)] = b;
        }
        fclose(f);
    }
    if (!worldSeed) { srand((unsigned)time(0)); worldSeed = ((unsigned)rand() * 7919u + (unsigned)time(0)) & 0xFFFFFF; if (!worldSeed) worldSeed = 1; dirty = true; }
}

static void sendTo(Client* c, const std::string& line) { if (c->tx.size() < (4u << 20)) c->tx += line + "\n"; else c->dead = true; }
static void broadcast(const std::string& line, Client* except = nullptr) { for (auto* c : clients) if (c->ok && c != except && !c->dead) sendTo(c, line); }
static int onlineCount() { int n = 0; for (auto* c : clients) if (c->ok && !c->dead) n++; return n; }

static std::string cleanText(const std::string& s, size_t maxLen) {
    std::string o; for (unsigned char ch : s) { if (ch == '\r' || ch == '\n' || ch == '\t') ch = ' '; if (ch >= 32) o += (char)ch; if (o.size() >= maxLen) break; }
    while (!o.empty() && o.back() == ' ') o.pop_back();
    size_t i = 0;
    while (i < o.size() && o[i] == ' ') i++;
    return o.substr(i);
}
static bool finiteIn(float v, float lim) { return std::isfinite(v) && std::fabs(v) < lim; }

static void handle(Client* c, const std::string& line) {
    char cmd[16] = { 0 }; if (sscanf(line.c_str(), "%15s", cmd) != 1) return;
    const char* rest = line.c_str() + strlen(cmd); while (*rest == ' ') rest++;
    std::string k = cmd;
    if (!c->ok) {
        if (k == "INFO") {   // запрос из списка серверов: имя, игроки, максимум
            std::string nm = g_srvName.empty() ? "Mir" : g_srvName; for (auto& ch : nm) if (ch == ' ') ch = '_';
            sendTo(c, "INFO " + nm + " " + std::to_string(onlineCount()) + " " + std::to_string(maxPlayers)); c->dead = true; return;
        }
        if (k != "HELLO") { c->dead = true; return; }
        char ver[16] = { 0 }, nm[64] = { 0 }, pw[64] = { 0 };
        if (sscanf(rest, "%15s %63s %63s", ver, nm, pw) < 2 || std::string(ver) != "NW1") { sendTo(c, "ERR Несовместимая версия клиента. Обновите игру."); c->dead = true; return; }
        if (!password.empty() && std::string(pw) != password) { sendTo(c, "ERR Неверный пароль сервера"); c->dead = true; LOG("%s: неверный пароль", c->ip.c_str()); return; }
        if (onlineCount() >= maxPlayers) { sendTo(c, "ERR Сервер заполнен"); c->dead = true; return; }
        std::string name = cleanText(nm, 16); for (auto& ch : name) if (ch == ' ') ch = '_'; if (name.empty()) name = "игрок";
        for (int tries = 0;; tries++) {   // уникальное имя
            std::string cand = tries ? name + std::to_string(tries + 1) : name; bool used = false;
            for (auto* o : clients) if (o->ok && o->name == cand) used = true;
            if (!used) { name = cand; break; }
        }
        c->name = name; c->id = nextId++; c->ok = true;
        sendTo(c, "WELCOME " + std::to_string(c->id) + " " + std::to_string(worldSeed));
        for (auto* o : clients) if (o != c && o->ok) {
            sendTo(c, "JOIN " + std::to_string(o->id) + " " + o->name);
            if (o->hasPos) { char b[160]; snprintf(b, sizeof b, "POS %d %d %.2f %.2f %.2f %.3f %.3f %d", o->id, o->key, o->x, o->y, o->z, o->yaw, o->pitch, o->flags); sendTo(c, b); }
        }
        for (auto& e : edits) { int kk = e.first; char b[64]; snprintf(b, sizeof b, "BLK %d %d %d %d", kk % MW, kk / (MW * MD), (kk / MW) % MD, e.second); sendTo(c, b); }
        broadcast("JOIN " + std::to_string(c->id) + " " + c->name, c);
        sendTo(c, "SYS " + (g_srvName.empty() ? std::string() : "Сервер «" + g_srvName + "». ") + "Добро пожаловать, " + c->name + "! Игроков онлайн: " + std::to_string(onlineCount()) + ". Чат: клавиша T.");
        LOG("+ %s зашёл   (онлайн: %d)", c->name.c_str(), onlineCount());
        return;
    }
    if (k == "PING") { sendTo(c, "PONG"); }
    else if (k == "POS") {
        int key, fl; float x, y, z, yw, pt;
        if (sscanf(rest, "%d %f %f %f %f %f %d", &key, &x, &y, &z, &yw, &pt, &fl) == 7 && finiteIn(x, 5000) && finiteIn(y, 5000) && finiteIn(z, 5000) && finiteIn(yw, 100) && finiteIn(pt, 100)) {
            c->key = key; c->x = x; c->y = y; c->z = z; c->yaw = yw; c->pitch = pt; c->flags = fl; c->hasPos = true;
            char b[160]; snprintf(b, sizeof b, "POS %d %d %.2f %.2f %.2f %.3f %.3f %d", c->id, key, x, y, z, yw, pt, fl); broadcast(b, c);
        }
    } else if (k == "HIT") {   // попадание: передаём урон цели, если оба в одном мире и достаточно близко
        int tid, dmg; double t = now();
        if (sscanf(rest, "%d %d", &tid, &dmg) != 2 || dmg < 1 || dmg > 60 || tid == c->id || !c->hasPos) return;
        if (t - c->hitT > 1.0) { c->hitT = t; c->hitN = 0; }
        if (++c->hitN > 20) return;
        for (auto* o : clients) if (o->ok && !o->dead && o->id == tid && o->hasPos && o->key == c->key) {
            float dx = o->x - c->x, dy = o->y - c->y, dz = o->z - c->z;
            if (dx * dx + dy * dy + dz * dz > 140.0f * 140.0f) return;
            sendTo(o, "HURT " + std::to_string(c->id) + " " + std::to_string(dmg)); break;
        }
    } else if (k == "KILL") {  // жертва сообщает, кто её убил
        int aid; double t = now(); if (sscanf(rest, "%d", &aid) != 1 || t - c->killT < 2.0) return; c->killT = t;
        for (auto* o : clients) if (o->ok && o->id == aid && o != c) { broadcast("SYS " + o->name + " убил игрока " + c->name); LOG("%s убил %s", o->name.c_str(), c->name.c_str()); break; }
    } else if (k == "CHAT") {
        double t = now(); if (t - c->lastChat < 0.4) return; c->lastChat = t;
        std::string text = cleanText(rest, 200); if (text.empty()) return;
        if (text == "/who") { std::string l = "SYS Онлайн:"; for (auto* o : clients) if (o->ok) l += " " + o->name; sendTo(c, l); return; }
        broadcast("CHAT " + c->name + " " + text);
        LOG("<%s> %s", c->name.c_str(), text.c_str());
    } else if (k == "BLK") {
        int x, y, z, b;
        if (sscanf(rest, "%d %d %d %d", &x, &y, &z, &b) == 4 && x >= 0 && x < MW && z >= 0 && z < MD && y >= 0 && y < MH && b >= 0 && b < 256) {
            edits[eKey(x, y, z)] = b; dirty = true;
            char s[64]; snprintf(s, sizeof s, "BLK %d %d %d %d", x, y, z, b); broadcast(s);   // всем, включая автора: порядок правок един для всех клиентов
        }
    }
}


// ---------------- Доступ из интернета: прямой IP (UPnP) -> bore -> pinggy -> serveo -> VPN ----------------
static void msleep(int ms) {
#ifdef _WIN32
    Sleep(ms);
#else
    usleep(ms * 1000);
#endif
}
// Безопасная запись строки, которую читает другой поток (буфер всегда заканчивается нулём).
static void setStr(char* dst, size_t n, const std::string& s) {
    std::vector<char> tmp(n, 0); size_t l = s.size() < n - 1 ? s.size() : n - 1; memcpy(tmp.data(), s.data(), l);
    memcpy(dst, tmp.data(), n);
}
static char g_alt[160]; static volatile int g_addrReady = 0, g_forceTunnel = 0, g_tunnel = 0;
static thr_t g_accTh; static bool g_accRunning = false;
static void setInfo(const std::string& s);
static volatile int g_vpnPrimary = 0;
static void setInfoRaw(const std::string& s) { setStr(g_info, sizeof g_info, s); }
static void setInfo(const std::string& s) { if (!g_vpnPrimary) setInfoRaw(s); }
static bool embeddedMode0 = false;   // true = сервер внутри игры
static void printBanner(const std::string& a, const char* via);
static void setAddr(const std::string& a, const char* via) {
    if (!embeddedMode0) { setStr(g_addr, sizeof g_addr, a); g_addrReady = 1; printBanner(a, via); return; }
    if (g_vpnPrimary) { setStr(g_alt, sizeof g_alt, std::string("Дополнительно, без VPN (") + via + "): " + a); printf("\n >>> Доп. адрес (%s): %s <<<\n", via, a.c_str()); fflush(stdout); return; }
    setStr(g_addr, sizeof g_addr, a); g_addrReady = 1; setInfo("");
    printf("\n >>> АДРЕС (%s): %s <<<\n Дайте его друзьям: «Подключиться» -> ввести этот адрес.\n", via, a.c_str()); fflush(stdout);
}

static void printBanner(const std::string& a, const char* via) {
    std::string v = via; if (v == "bore") v = "интернет-туннель bore.pub, адрес сохраняется между запусками";
    printf("\n==============================================\n  Сервер «%s» запущен\n\n  АДРЕС ДЛЯ ДРУЗЕЙ:  %s\n  (%s)\n\n  Друзья: игра -> Онлайн -> Подключиться -> этот адрес.\n  Заходить в игру самому не нужно.\n==============================================\n  Команды: who - кто онлайн, stop - выключить\n\n", g_srvName.c_str(), a.c_str(), v.c_str());
    if (FILE* f = fopen("server_address.txt", "w")) { fprintf(f, "%s\n", a.c_str()); fclose(f); }
    fflush(stdout);
}

static std::string readFile(const char* path, size_t cap = 60000) {
    FILE* f = fopen(path, "rb"); if (!f) return "";
    std::string all; char b[1024]; size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0 && all.size() < cap) all.append(b, n);
    fclose(f); return all;
}
static bool fileExists(const char* p) { FILE* f = fopen(p, "rb"); if (f) { fclose(f); return true; } return false; }

// Запуск скрытого процесса. wait=true: ждать завершения (с проверкой running), вернуть код выхода (-1 = ошибка/таймаут).
#ifdef _WIN32
static DWORD g_tunPid = 0;
static int runHidden(const std::string& cmdline, bool wait, int timeoutMs, DWORD* pidOut = nullptr) {
    STARTUPINFOA si; memset(&si, 0, sizeof si); si.cb = sizeof si; si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi; memset(&pi, 0, sizeof pi);
    std::string full = "cmd /c \"" + cmdline + "\"";
    if (!CreateProcessA(NULL, &full[0], NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return -1;
    if (pidOut) *pidOut = pi.dwProcessId;
    int code = 0;
    if (wait) {
        int waited = 0; code = -1;
        for (;;) {
            DWORD r = WaitForSingleObject(pi.hProcess, 100);
            if (r == WAIT_OBJECT_0) { DWORD ec = 1; GetExitCodeProcess(pi.hProcess, &ec); code = (int)ec; break; }
            waited += 100; if (waited >= timeoutMs || !running) { TerminateProcess(pi.hProcess, 1); break; }
        }
    }
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread); return code;
}
static void killTunnel() {
    if (g_tunPid) { runHidden("taskkill /F /T /PID " + std::to_string((unsigned long)g_tunPid), true, 4000); g_tunPid = 0; }
}
// keepStdin: ssh завершает сессию, если ввод закрыт, поэтому кормим его бесконечным ping (убивается вместе с деревом процессов).
static bool startTunnelProc(const std::string& cmd, const char* log, bool keepStdin = false) {
    remove(log); killTunnel();
    std::string full = keepStdin ? "ping -n 100000 127.0.0.1 | " + cmd + " > " + log + " 2>&1" : cmd + " > " + log + " 2>&1 < NUL";
    return runHidden(full, false, 0, &g_tunPid) == 0 && g_tunPid != 0;
}
static bool tunnelAlive() {   // cmd.exe с туннелем ещё жив? (если bore/ssh сразу упал — не ждём весь таймаут)
    if (!g_tunPid) return false;
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, g_tunPid); if (!h) return false;
    bool alive = WaitForSingleObject(h, 0) == WAIT_TIMEOUT; CloseHandle(h); return alive;
}
#define NULDEV "NUL"
#else
static std::string g_tunTag;
static bool tunnelAlive() { return true; }
static void killTunnel() { if (!g_tunTag.empty()) { if (system(("pkill -f '" + g_tunTag + "' >/dev/null 2>&1").c_str())) {} g_tunTag.clear(); } }
static bool startTunnelProc(const std::string& cmd, const char* log, bool keepStdin = false) {
    remove(log); killTunnel(); g_tunTag = cmd;
    return system(("(" + std::string(keepStdin ? "tail -f /dev/null | " : "") + cmd + " > " + log + " 2>&1 " + (keepStdin ? "" : "< /dev/null ") + "&)").c_str()) == 0;
}
#define NULDEV "/dev/null"
#endif

static bool haveExe(const char* name) {   // есть ли программа в PATH
#ifdef _WIN32
    return runHidden(std::string("where ") + name + " >NUL 2>&1", true, 4000) == 0;
#else
    return system((std::string("command -v ") + name + " >/dev/null 2>&1").c_str()) == 0;
#endif
}

// Ждём, пока в логе туннеля появится адрес. parse возвращает адрес или "".
static std::string waitForAddr(const char* log, std::string (*parse)(const std::string&), int seconds) {
    for (int i = 0; i < seconds * 4 && running; i++) {
        msleep(250);
        std::string a = parse(readFile(log)); if (!a.empty()) return a;
        if (i > 8 && !tunnelAlive()) { a = parse(readFile(log)); return a; }   // процесс уже завершился с ошибкой
    }
    return "";
}
static std::string parseBore(const std::string& all) {
    size_t p = 0;
    while ((p = all.find("bore.pub:", p)) != std::string::npos) {
        p += 9; int n = atoi(all.c_str() + p);
        if (n > 0 && n != 7835 && n < 65536) return "bore.pub:" + std::to_string(n);
    }
    return "";
}
static std::string parsePinggy(const std::string& all) {
    size_t p = all.find("tcp://"); if (p == std::string::npos) return "";
    p += 6; size_t e = p; while (e < all.size() && (isalnum((unsigned char)all[e]) || all[e] == '.' || all[e] == '-' || all[e] == ':')) e++;
    std::string a = all.substr(p, e - p);
    return a.find(':') != std::string::npos && a.find('.') != std::string::npos && a.back() != ':' ? a : "";
}
static std::string parseServeo(const std::string& all) {
    size_t p = all.find("serveo.net:"); if (p == std::string::npos) return "";
    int n = atoi(all.c_str() + p + 11); return n > 0 && n < 65536 ? "serveo.net:" + std::to_string(n) : "";
}

// Последняя осмысленная строка лога — чтобы показать игроку причину.
static std::string lastLine(const char* log) {
    std::string s0 = readFile(log, 8000), s;
    for (size_t i = 0; i < s0.size(); i++) {   // убрать ANSI-цвета и управляющие символы
        unsigned char c = s0[i];
        if (c == 27) { i++; while (i < s0.size() && !isalpha((unsigned char)s0[i])) i++; continue; }
        if (c == '\n' || c >= 32) s += (char)c;
    }
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    size_t p = s.rfind('\n'); if (p != std::string::npos) s = s.substr(p + 1);
    while (!s.empty() && s.back() == '\r') s.pop_back();
    if (s.size() > 90) s = s.substr(0, 90);
    return s;
}

static std::string why;   // причины отказов по каждому туннелю
static bool embeddedMode = false;
static bool tryBore(int port) {
    if (!fileExists("bore.exe")
#ifndef _WIN32
        && !haveExe("bore")
#endif
       ) {
#if defined(_WIN32) && !defined(NW_EMBED)
        // Только в отдельном сервере: скрытая загрузка bore.exe. В самой игре этого нет: скрытый PowerShell, качающий exe, выглядит как вирус для антивирусов.
        setInfo("Скачиваю bore.exe (один раз)...");
        runHidden("powershell -NoProfile -ExecutionPolicy Bypass -File get_bore.ps1", true, 90000);
        if (!fileExists("bore.exe")) return false;
#else
        return false;
#endif
    }
    for (int attempt = 1; attempt <= 2 && running; attempt++) {
        setInfo("Туннель bore.pub (попытка " + std::to_string(attempt) + "/2)...");
#ifdef _WIN32
        std::string cmd = "bore.exe local " + std::to_string(port) + " --to bore.pub";
#else
        std::string cmd = "bore local " + std::to_string(port) + " --to bore.pub";
#endif
        int wantPort = (!embeddedMode && attempt == 1) ? atoi(readFile("tunnel_port.txt", 16).c_str()) : 0;   // тот же адрес, что и в прошлый раз
        if (wantPort >= 1024 && wantPort < 65536) cmd += " --port " + std::to_string(wantPort);
        if (!startTunnelProc(cmd, "bore.log")) continue;
        std::string a = waitForAddr("bore.log", parseBore, 20);
        if (!a.empty()) {
            g_tunnel = 1;
            if (!embeddedMode) { if (FILE* pf = fopen("tunnel_port.txt", "w")) { fprintf(pf, "%d\n", atoi(a.c_str() + a.find(':') + 1)); fclose(pf); } }   // запомнить порт
            setAddr(a, "bore"); return true;
        }
        killTunnel();
    }
    why += "bore: " + (lastLine("bore.log").empty() ? std::string("нет ответа") : lastLine("bore.log")) + "; ";
    return false;
}
static bool trySsh(int port, const char* name, const std::string& target, const char* log, std::string (*parse)(const std::string&), int secs) {
    if (!haveExe("ssh")) { why += std::string(name) + ": ssh не найден (Параметры Windows → Дополнительные компоненты → OpenSSH-клиент); "; return false; }
    setInfo(std::string("Туннель ") + name + "...");
    if (!startTunnelProc(target, log, true)) { why += std::string(name) + ": не запустился; "; return false; }
    std::string a = waitForAddr(log, parse, secs);
    if (!a.empty()) { g_tunnel = 2; setAddr(a, name); return true; }
    killTunnel(); why += std::string(name) + ": " + (lastLine(log).empty() ? "нет ответа за " + std::to_string(secs) + " с" : lastLine(log)) + "; "; return false;
}

// Адреса этого компьютера в VPN-сетях (Radmin 26.x, Hamachi 25.x, Tailscale 100.64-127, ZeroTier 10.147.x) и в локальной сети.
static std::string vpnAddr(int port, std::string* lanOut) {
    char host[256] = { 0 }; if (gethostname(host, sizeof host - 1) != 0) return "";
    struct addrinfo hints; memset(&hints, 0, sizeof hints); hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr; if (getaddrinfo(host, nullptr, &hints, &res) != 0 || !res) return "";
    std::string vpn, lan;
    for (struct addrinfo* r = res; r; r = r->ai_next) {
        std::string ip = inet_ntoa(((struct sockaddr_in*)r->ai_addr)->sin_addr); int a = 0, b = 0; sscanf(ip.c_str(), "%d.%d", &a, &b);
        if (a == 26 || a == 25 || (a == 100 && b >= 64 && b <= 127) || (a == 10 && b == 147)) { if (vpn.empty() || a == 26) vpn = ip; }
        else if (a == 192 || a == 10 || (a == 172 && b >= 16 && b <= 31)) { if (lan.empty()) lan = ip; }
    }
    freeaddrinfo(res);
#ifdef _WIN32
    if (vpn.empty()) {   // запасной способ: разобрать вывод ipconfig (любой язык Windows)
        runHidden("ipconfig > nw_ip.tmp 2>&1", true, 6000);
        std::string t = readFile("nw_ip.tmp", 20000); remove("nw_ip.tmp");
        for (size_t i = 0; i < t.size(); i++) {
            if (!isdigit((unsigned char)t[i]) || (i && (isdigit((unsigned char)t[i - 1]) || t[i - 1] == '.'))) continue;
            int a = 0, b = 0, c = 0, d = 0, n = 0;
            if (sscanf(t.c_str() + i, "%d.%d.%d.%d%n", &a, &b, &c, &d, &n) == 4 && n > 0 && a == 26) { vpn = std::to_string(a) + "." + std::to_string(b) + "." + std::to_string(c) + "." + std::to_string(d); break; }
        }
    }
#endif
    if (lanOut && !lan.empty()) *lanOut = lan + ":" + std::to_string(port);
    return vpn.empty() ? "" : vpn + ":" + std::to_string(port);
}

// Отдельный сервер (cmd): интернет-адрес без VPN. Туннель (bore, порт запоминается) -> pinggy -> serveo -> прямой IP (UPnP).
static void dedicatedAccess(int port) {
    why.clear(); std::string lan, vpn = vpnAddr(port, &lan);
    const std::string P = std::to_string(port);
    const std::string sshBase = "ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=" NULDEV " -o ServerAliveInterval=20 -o ExitOnForwardFailure=yes -o ConnectTimeout=12 -o LogLevel=ERROR -tt ";
    bool ok = running && tryBore(port);
    if (!ok && running) ok = trySsh(port, "pinggy.io", sshBase + "-p 443 -R0:localhost:" + P + " tcp@a.pinggy.io", "pinggy.log", parsePinggy, 25);
    if (!ok && running) ok = trySsh(port, "serveo.net", sshBase + "-R " + P + ":localhost:" + P + " serveo.net", "serveo.log", parseServeo, 20);
    if (!ok && running) {
        autonet::Upnp u = autonet::discover(); std::string pub = autonet::publicIp(); bool opened = u.found && autonet::openPort(u, port);
        g_upnp = u; g_opened = opened ? 1 : 0;
        bool grey = (!u.extIp.empty() && autonet::isPrivateIp(u.extIp)) || (!u.extIp.empty() && !pub.empty() && u.extIp != pub);
        if (opened && !grey && !pub.empty()) { setAddr(pub + ":" + P, "прямой IP, порт открыт автоматически"); ok = true; }
    }
    if (!ok && running) {
        printf("\n[!] Интернет-адрес получить не удалось. %s\n", why.c_str()); fflush(stdout);
        if (!vpn.empty()) setAddr(vpn, "Radmin/Hamachi VPN: друзья должны быть в вашей сети");   // адрес попадёт и в список серверов
        else {
            if (!lan.empty()) printf("    В одной Wi-Fi/LAN сети: %s\n", lan.c_str());
            printf("    Сервер при этом работает, порт %d открыт для подключений.\n\n", port); fflush(stdout);
        }
    }
    g_accessDone = 1;
}

// Определить, как друзьям зайти. Для встроенного сервера: прямой IP -> bore -> pinggy -> serveo -> VPN.
static void setupAccess(int port, bool embedded) {
    if (!embedded) { dedicatedAccess(port); return; }
    g_addrReady = 0; g_tunnel = 0; setStr(g_alt, sizeof g_alt, ""); why.clear(); embeddedMode = embedded;
    std::string lan, vpn = vpnAddr(port, &lan);
    if (!vpn.empty()) setStr(g_alt, sizeof g_alt, "Radmin/Hamachi/Tailscale (друзья в той же VPN-сети): " + vpn);
    else if (!lan.empty()) setStr(g_alt, sizeof g_alt, "В одной Wi-Fi/LAN сети: " + lan);

    if (!vpn.empty() && embedded) {   // Radmin/Hamachi уже включён: сразу показываем его адрес, туннели ищем дополнительно
        g_vpnPrimary = 1; setStr(g_addr, sizeof g_addr, vpn); g_addrReady = 1; setStr(g_alt, sizeof g_alt, "");
        setInfoRaw("Адрес Radmin/Hamachi VPN: друзья должны быть в вашей сети (Radmin: «Создать сеть» → друзья «Присоединиться»). Параллельно ищу интернет-туннель...");
        printf("\n >>> АДРЕС (VPN): %s <<<\n", vpn.c_str()); fflush(stdout);
    } else g_vpnPrimary = 0;
    bool skipDirect = g_forceTunnel != 0;
    std::string pub; autonet::Upnp u; bool opened = false, grey = false;
    if (!skipDirect) {
        setInfo("Проверяю прямое подключение (UPnP)...");
        pub = autonet::publicIp(); u = autonet::discover();
        if (u.found) opened = autonet::openPort(u, port);
        g_upnp = u; g_opened = opened ? 1 : 0;
        grey = (!u.extIp.empty() && autonet::isPrivateIp(u.extIp)) || (!u.extIp.empty() && !pub.empty() && u.extIp != pub);
        if (opened && !grey && !pub.empty()) {
            setAddr(pub + ":" + std::to_string(port), "прямой IP");
            if (!g_vpnPrimary) setInfo("Прямой IP (порт открыт через UPnP). Если друзья не заходят — нажмите F6: включится туннель.");
            g_accessDone = 1; return;
        }
        if (!embedded) {     // отдельный сервер без игры: туннели не нужны, это обычно VPS или ручной проброс
            std::string info;
            if (grey) info = "Серый IP (CGNAT): по IP не зайти. Используйте VPS, Radmin VPN или встроенный сервер в игре (там есть туннели).";
            else if (!u.found) info = "UPnP не найден: пробросьте TCP-порт " + std::to_string(port) + " на роутере.";
            else if (!opened) info = "Не удалось открыть порт " + std::to_string(port) + " на роутере: пробросьте вручную.";
            setInfo(info);
            if (!pub.empty()) { setStr(g_addr, sizeof g_addr, pub + ":" + std::to_string(port)); g_addrReady = 1; }
            printf("\n----------------------------------------------\n Внешний IP: %s\n %s\n", pub.empty() ? "не определён (нет интернета?)" : pub.c_str(), info.empty() ? "Роутер: порт открыт автоматически (UPnP)" : info.c_str());
            if (!pub.empty()) { printf("\n >>> АДРЕС ВАШЕГО СЕРВЕРА: %s <<<\n", g_addr); if (FILE* f = fopen("server_address.txt", "w")) { fprintf(f, "%s\n", g_addr); fclose(f); } }
            printf("----------------------------------------------\n\n"); fflush(stdout);
            g_accessDone = 1; return;
        }
    }
    g_forceTunnel = 0;

    // Туннели: по очереди, пока какой-нибудь не заработает.
    if (running && tryBore(port)) { g_accessDone = 1; return; }
    const std::string P = std::to_string(port);
    const std::string sshBase = "ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=" NULDEV " -o ServerAliveInterval=20 -o ExitOnForwardFailure=yes -o ConnectTimeout=12 -o LogLevel=ERROR -tt ";
    if (running && trySsh(port, "pinggy.io", sshBase + "-p 443 -R0:localhost:" + P + " tcp@a.pinggy.io", "pinggy.log", parsePinggy, 25)) {
        setInfo("Туннель pinggy: бесплатно на 60 минут, потом адрес сменится (перезапустите сервер)."); g_accessDone = 1; return;
    }
    if (running && trySsh(port, "serveo.net", sshBase + "-R " + P + ":localhost:" + P + " serveo.net", "serveo.log", parseServeo, 20)) { g_accessDone = 1; return; }

    // Ничего не вышло.
    if (g_vpnPrimary) { setInfoRaw("Адрес Radmin/Hamachi VPN: друзья должны быть в вашей сети (Radmin: «Создать сеть» → друзья «Присоединиться»). Интернет-туннели не нашлись, но через VPN всё работает."); g_accessDone = 1; return; }
    if (!vpn.empty()) {
        setStr(g_addr, sizeof g_addr, vpn); g_addrReady = 1;
        setInfo("Интернет-туннели недоступны. " + why + "Показан адрес вашей VPN-сети: друзья должны быть в ней же (Radmin VPN / Hamachi / Tailscale).");
    } else if (!pub.empty() && !grey && opened) {
        setStr(g_addr, sizeof g_addr, pub + ":" + P); g_addrReady = 1; setInfo("Туннели недоступны, показан прямой IP.");
    } else {
        setInfo("Интернет-туннели недоступны. " + why + "Выход: Radmin VPN — все входят в одну сеть, перезапустите сервер, и здесь появится адрес 26.x.x.x:" + P + ".");
    }
    printf("\n[!] %s\n", g_info); fflush(stdout);
    g_accessDone = 1;
}
static void accessThread(int port) { setupAccess(port, true); g_accRunning = false; }
static void accessThreadDed(int port) { setupAccess(port, false); g_accRunning = false; }

static volatile int g_cmd = 0;
static std::string g_pubAddr; static double g_pubT = 0;
static void cmdThread(int) {
    char l[64];
    while (fgets(l, sizeof l, stdin)) {
        std::string c = l; while (!c.empty() && (c.back() == '\n' || c.back() == '\r' || c.back() == ' ')) c.pop_back();
        for (auto& ch : c) ch = (char)tolower((unsigned char)ch);
        if (c == "who" || c == "list") g_cmd = 1; else if (c == "stop" || c == "exit" || c == "quit") g_cmd = 2; else if (!c.empty()) g_cmd = 3;
    }
}
static int serverMain(int port, bool embedded) {
    embeddedMode0 = embedded; embeddedMode = embedded;
    g_pubAddr.clear();
    running = true; g_tunnel = 0; g_listening = 0; g_accessDone = 0; g_opened = 0; g_addrReady = 0; g_forceTunnel = 0; g_addr[0] = 0; g_info[0] = 0; g_err[0] = 0; g_alt[0] = 0;
    if (port <= 0 || port > 65535) port = 7777;
    if (maxPlayers < 1) maxPlayers = 1;
    if (maxPlayers > 200) maxPlayers = 200;
    sock_init(); if (!embedded) { signal(SIGINT, onSig); signal(SIGTERM, onSig); spawn(cmdThread, 0); }
    loadWorld();

    sock_t ls = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1; setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof(one));
    struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_ANY); a.sin_port = htons((unsigned short)port);
    if (bind(ls, (struct sockaddr*)&a, sizeof a) != 0 || listen(ls, 64) != 0) { snprintf(g_err, sizeof g_err, "Не удалось занять порт %d (уже запущен другой сервер?)", port); printf("%s\n", g_err); sock_close(ls); return 1; }
    sock_nonblock(ls);
    if (embedded) printf("NightWatch PSX server: порт %d, мир (seed) %u\n", port, worldSeed);
    else printf("==============================================\n  NightWatch PSX · сервер «%s»\n  порт %d · пароль: %s · макс. игроков: %d\n  мир «%s»: %s\n==============================================\n",
                g_srvName.c_str(), port, password.empty() ? "нет" : "есть", maxPlayers, g_srvName.c_str(), edits.empty() ? "новый" : ("загружен, правок блоков: " + std::to_string(edits.size())).c_str());
    fflush(stdout);
    lastSave = now();

    g_listening = 1;
    if (embedded) { g_accRunning = true; g_accTh = spawn(accessThread, port); }        // в фоне, чтобы не задерживать игроков
    else { printf("\n  Получаю интернет-адрес (5-20 секунд)...\n"); fflush(stdout); g_accRunning = true; g_accTh = spawn(accessThreadDed, port); }

    while (running) {
        fd_set rf, wf; FD_ZERO(&rf); FD_ZERO(&wf); FD_SET(ls, &rf); int mx = (int)ls;
        for (auto* c : clients) { FD_SET(c->s, &rf); if (!c->tx.empty()) FD_SET(c->s, &wf); if ((int)c->s > mx) mx = (int)c->s; }
        struct timeval tv = { 0, 50000 };
        select(mx + 1, &rf, &wf, nullptr, &tv);
        double t = now();
        if (FD_ISSET(ls, &rf)) {
            for (;;) {
                struct sockaddr_in ca; socklen_t cl = sizeof ca; sock_t ns = accept(ls, (struct sockaddr*)&ca, &cl);
                if (ns == BAD_SOCK) break;
                if (clients.size() >= 400) { sock_close(ns); continue; }
                sock_nonblock(ns); sock_nodelay(ns);
                Client* c = new Client(); c->s = ns; c->lastRx = t; c->winT = t; c->ip = inet_ntoa(ca.sin_addr); clients.push_back(c);
            }
        }
        for (auto* c : clients) {
            if (c->dead) continue;
            if (FD_ISSET(c->s, &rf)) {
                char buf[4096];
                for (;;) {
                    int n = (int)recv(c->s, buf, sizeof buf, 0);
                    if (n > 0) { c->rx.append(buf, n); c->lastRx = t; if (c->rx.size() > 8192 && c->rx.find('\n') == std::string::npos) { c->dead = true; break; } }
                    else if (n == 0) { c->dead = true; break; }
                    else { if (!sock_wouldblock()) c->dead = true; break; }
                }
                size_t p;
                while (!c->dead && (p = c->rx.find('\n')) != std::string::npos) {
                    std::string line = c->rx.substr(0, p); c->rx.erase(0, p + 1);
                    if (t - c->winT > 1.0) { c->winT = t; c->winN = 0; }
                    if (++c->winN > 120) { c->dead = true; LOG("%s: флуд, отключён", c->ip.c_str()); break; }
                    if (line.size() > 400) continue;
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    handle(c, line);
                }
            }
            if (!c->dead && !c->tx.empty()) {
                int n = (int)send(c->s, c->tx.data(), (int)c->tx.size(), SOCK_NOSIGNAL);
                if (n > 0) c->tx.erase(0, n); else if (!sock_wouldblock()) c->dead = true;
            }
            if (!c->dead && t - c->lastRx > 25.0) { c->dead = true; LOG("%s: таймаут", c->ok ? c->name.c_str() : c->ip.c_str()); }
        }
        for (size_t i = 0; i < clients.size();) {
            Client* c = clients[i];
            if (c->dead) {
                // дать досылать последнее сообщение (ERR), если успели
                if (!c->tx.empty()) { send(c->s, c->tx.data(), (int)c->tx.size(), SOCK_NOSIGNAL); }
                sock_close(c->s); clients.erase(clients.begin() + i);
                if (c->ok) { broadcast("LEAVE " + std::to_string(c->id)); LOG("- %s вышел   (онлайн: %d)", c->name.c_str(), onlineCount()); }
                delete c;
            } else i++;
        }
        if (g_addrReady && g_pubAddr != g_addr) { g_pubAddr = g_addr; slist::publish(g_pubAddr); g_pubT = t; }   // адрес появился или сменился
        else if (!g_pubAddr.empty() && t - g_pubT > 1200.0) { slist::publish(g_pubAddr); g_pubT = t; }   // раз в 20 минут: каталог хранит сообщения ограниченное время
        if (g_cmd) {
            int cm = g_cmd; g_cmd = 0;
            if (cm == 1) { std::string l; for (auto* o : clients) if (o->ok) l += (l.empty() ? "" : ", ") + o->name; printf("  Онлайн (%d): %s\n", onlineCount(), l.empty() ? "никого" : l.c_str()); fflush(stdout); }
            else if (cm == 2) running = false;
            else { printf("  Команды: who - кто онлайн, stop - выключить\n"); fflush(stdout); }
        }
        if (dirty && t - lastSave > 15.0) { saveWorld(); lastSave = t; }
    }
    printf("\nСохраняю мир и выключаюсь...\n"); saveWorld();
    if (!g_pubAddr.empty()) { slist::unpublish(g_pubAddr); g_pubAddr.clear(); }
    for (auto* c : clients) { sock_close(c->s); delete c; }
    clients.clear();
    sock_close(ls); g_listening = 0;
    if (g_accTh) { joinThr(g_accTh); g_accTh = 0; }      // дождаться потока доступа (он проверяет running)
    if (embedded) killTunnel();
    if (g_opened && (!embedded || g_accessDone)) autonet::closePort(g_upnp, port);
    return 0;
}

#ifdef NW_EMBED
namespace hostsrv {
static thr_t th; static bool started = false; static int hport = 7777;
static void tmain(int) { serverMain(hport, true); }
bool start(int port, const char* name) {
    if (started) return true;
    g_srvName = name ? name : ""; hport = port; started = true; g_err[0] = 0; g_listening = 0; g_addr[0] = 0; g_info[0] = 0; g_addrReady = 0; g_accTh = 0;
    th = spawn(tmain, 0); return true;
}
void stop() { if (!started) return; running = false; joinThr(th); started = false; g_listening = 0; }
// F6: прямой IP не работает -> включить туннели
void retryWithTunnel() {
    if (!started || !g_listening || g_accRunning || !g_accessDone) return;
    killTunnel(); g_addr[0] = 0; g_addrReady = 0; g_accessDone = 0; g_forceTunnel = 1; g_accRunning = true;
    if (g_accTh) joinThr(g_accTh);
    g_accTh = spawn(accessThread, hport);
}
bool listening() { return g_listening != 0; }
const char* error() { return g_err; }
const char* address() { return g_addrReady ? g_addr : ""; }
const char* info() { return g_info; }
const char* alt() { return g_alt; }
}
#else
int main(int argc, char** argv) {
    int port = 7777;
    if (FILE* f = fopen("server.cfg", "r")) {
        char l[128]; while (fgets(l, sizeof l, f)) { int v; char s[96]; if (sscanf(l, "port=%d", &v) == 1) port = v; else if (sscanf(l, "max=%d", &v) == 1) maxPlayers = v; else if (sscanf(l, "password=%95s", s) == 1) password = s; else if (sscanf(l, "name=%95[^\r\n]", s) == 1) g_srvName = s; }
        fclose(f);
    }
    if (g_srvName.empty()) g_srvName = "Mir";
    if (argc > 1) port = atoi(argv[1]);
    if (argc > 2) password = argv[2];
    return serverMain(port, false);
}
#endif
