#include "serverlist.h"
#include "sock.h"
#ifdef _WIN32
  #include <windows.h>
#else
  #include <pthread.h>
  #include <sys/wait.h>
#endif
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

namespace slist {
static volatile int g_state = 0;
static std::string g_err;
static std::vector<Entry> g_list;

static std::string dirUrl() {
    const char* e = getenv("NW_DIR_URL");
    return (e && *e) ? e : "https://ntfy.sh/nightwatch-psx-servers-k7q2";
}
#ifdef _WIN32
static const char* CURL = "curl.exe";
#else
static const char* CURL = "curl";
#endif

static double nowSec() { using namespace std::chrono; return duration_cast<duration<double>>(steady_clock::now().time_since_epoch()).count(); }

// Запустить команду скрыто и дождаться (с таймаутом). Возврат: код выхода, -1 — не запустилась/таймаут.
static int runCmd(const std::string& cmd, int timeoutMs) {
#ifdef _WIN32
    STARTUPINFOA si; memset(&si, 0, sizeof si); si.cb = sizeof si; si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi; memset(&pi, 0, sizeof pi);
    std::string full = "cmd /c \"" + cmd + "\"";
    if (!CreateProcessA(NULL, &full[0], NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return -1;
    int code = -1;
    if (WaitForSingleObject(pi.hProcess, timeoutMs) == WAIT_OBJECT_0) { DWORD ec = 1; GetExitCodeProcess(pi.hProcess, &ec); code = (int)ec; }
    else TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    return code;
#else
    (void)timeoutMs;
    int r = system(cmd.c_str());
    return (r == -1) ? -1 : (WIFEXITED(r) ? WEXITSTATUS(r) : -1);
#endif
}

typedef void (*thr_fn)(void*);
#ifdef _WIN32
struct ThrBox { thr_fn fn; void* a; };
static DWORD WINAPI thrTramp(LPVOID p) { ThrBox b = *(ThrBox*)p; delete (ThrBox*)p; b.fn(b.a); return 0; }
static void spawnThr(thr_fn fn, void* a) { HANDLE h = CreateThread(0, 0, thrTramp, new ThrBox{ fn, a }, 0, 0); if (h) CloseHandle(h); }
#else
struct ThrBox { thr_fn fn; void* a; };
static void* thrTramp(void* p) { ThrBox b = *(ThrBox*)p; delete (ThrBox*)p; b.fn(b.a); return nullptr; }
static void spawnThr(thr_fn fn, void* a) { pthread_t h; if (pthread_create(&h, nullptr, thrTramp, new ThrBox{ fn, a }) == 0) pthread_detach(h); }
#endif

static std::string readAll(const std::string& path) {
    std::string s; FILE* f = fopen(path.c_str(), "rb"); if (!f) return s;
    char b[4096]; size_t n; while ((n = fread(b, 1, sizeof b, f)) > 0 && s.size() < (1u << 20)) s.append(b, n);
    fclose(f); return s;
}

// Достать строку "message":"..." из JSON-строки ntfy (с разбором \" \\ \/ \uXXXX).
static bool jsonMessage(const std::string& line, std::string& out) {
    // "message" встречается и как значение поля event, поэтому ищем его именно как имя поля (дальше идёт двоеточие)
    size_t p = 0;
    for (;;) {
        p = line.find("\"message\"", p); if (p == std::string::npos) return false;
        p += 9; size_t q = p; while (q < line.size() && line[q] == ' ') q++;
        if (q < line.size() && line[q] == ':') { p = q + 1; break; }
    }
    while (p < line.size() && line[p] == ' ') p++;
    if (p >= line.size() || line[p] != '"') return false;
    p++; out.clear();
    for (; p < line.size(); p++) {
        char c = line[p];
        if (c == '"') return true;
        if (c == '\\' && p + 1 < line.size()) {
            char e = line[++p];
            if (e == 'u' && p + 4 < line.size()) { unsigned v = (unsigned)strtoul(line.substr(p + 1, 4).c_str(), nullptr, 16); p += 4; out += (v < 128) ? (char)v : '?'; }
            else out += e == 'n' ? ' ' : e;
        } else out += c;
    }
    return false;
}
static bool goodAddr(const std::string& a) {
    if (a.size() < 3 || a.size() > 60 || a.find(':') == std::string::npos) return false;
    for (char c : a) if (!(isalnum((unsigned char)c) || c == '.' || c == ':' || c == '-')) return false;
    return true;
}
static bool isVpnAddr(const std::string& a) {
    int x = 0, y = 0; if (sscanf(a.c_str(), "%d.%d", &x, &y) != 2) return false;
    return x == 26 || x == 25 || (x == 100 && y >= 64 && y <= 127) || (x == 10 && y == 147);
}

// Параллельная проверка адресов: подключиться, отправить INFO, прочитать «INFO имя игроки максимум».
struct Probe { std::string addr; sock_t s = BAD_SOCK; int stage = 0; double t0 = 0; std::string rx; Entry e; bool ok = false; };
static void probeAll(std::vector<Probe>& v, double totalSec) {
    sock_init();
    for (auto& p : v) {
        size_t c = p.addr.rfind(':'); std::string host = p.addr.substr(0, c); int port = atoi(p.addr.c_str() + c + 1);
        if (port <= 0 || port > 65535) { p.stage = 9; continue; }
        struct addrinfo hints; memset(&hints, 0, sizeof hints); hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
        struct addrinfo* res = nullptr; char ps[16]; snprintf(ps, sizeof ps, "%d", port);
        if (getaddrinfo(host.c_str(), ps, &hints, &res) != 0 || !res) { p.stage = 9; continue; }
        p.s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (p.s == BAD_SOCK) { freeaddrinfo(res); p.stage = 9; continue; }
        sock_nonblock(p.s); p.t0 = nowSec();
        int r = connect(p.s, res->ai_addr, (int)res->ai_addrlen); freeaddrinfo(res);
        if (r != 0 && !sock_wouldblock()) { sock_close(p.s); p.s = BAD_SOCK; p.stage = 9; continue; }
        p.stage = 1;
    }
    double end = nowSec() + totalSec;
    while (nowSec() < end) {
        fd_set rf, wf; FD_ZERO(&rf); FD_ZERO(&wf); int mx = -1, active = 0;
        for (auto& p : v) {
            if (p.stage == 1) { FD_SET(p.s, &wf); active++; if ((int)p.s > mx) mx = (int)p.s; }
            else if (p.stage == 2) { FD_SET(p.s, &rf); active++; if ((int)p.s > mx) mx = (int)p.s; }
        }
        if (!active) break;
        struct timeval tv = { 0, 50000 };
        select(mx + 1, &rf, &wf, nullptr, &tv);
        for (auto& p : v) {
            if (p.stage == 1 && FD_ISSET(p.s, &wf)) {
                int soerr = 0; socklen_t sl = sizeof soerr; getsockopt(p.s, SOL_SOCKET, SO_ERROR, (char*)&soerr, &sl);
                if (soerr) { sock_close(p.s); p.s = BAD_SOCK; p.stage = 9; continue; }
                const char* q = "INFO\n"; send(p.s, q, 5, SOCK_NOSIGNAL); p.stage = 2;
            } else if (p.stage == 2 && FD_ISSET(p.s, &rf)) {
                char b[512]; int n = (int)recv(p.s, b, sizeof b, 0);
                if (n > 0) p.rx.append(b, n);
                size_t nl = p.rx.find('\n');
                if (nl != std::string::npos) {
                    char nm[80] = { 0 }; int pl = 0, mp = 0;
                    if (sscanf(p.rx.c_str(), "INFO %79s %d %d", nm, &pl, &mp) == 3 && mp > 0 && mp <= 1000 && pl >= 0) {
                        p.e.addr = p.addr; p.e.name = nm; for (auto& ch : p.e.name) if (ch == '_') ch = ' ';
                        p.e.players = pl; p.e.maxp = mp; p.e.ping = (int)((nowSec() - p.t0) * 1000.0); p.e.vpn = isVpnAddr(p.addr); p.ok = true;
                    }
                    sock_close(p.s); p.s = BAD_SOCK; p.stage = 9;
                } else if (n == 0 || (n < 0 && !sock_wouldblock())) { sock_close(p.s); p.s = BAD_SOCK; p.stage = 9; }
            }
        }
    }
    for (auto& p : v) if (p.s != BAD_SOCK) { sock_close(p.s); p.s = BAD_SOCK; }
}

static void fetchThread(void*) {
    const std::string tmp = "nw_servers.tmp"; remove(tmp.c_str());
    int rc = runCmd(std::string(CURL) + " -s -f -m 10 \"" + dirUrl() + "/json?poll=1&since=all\" > " + tmp, 15000);
    std::string body = readAll(tmp); remove(tmp.c_str());
    if (rc != 0) { g_err = "Каталог серверов недоступен (нет интернета, curl или доступа к ntfy.sh). Подключитесь по адресу."; g_state = 3; return; }
    // события идут по порядку: "+адрес" добавляет, "-адрес" убирает
    std::vector<std::string> order; std::map<std::string, bool> alive;
    size_t pos = 0;
    while (pos < body.size()) {
        size_t e = body.find('\n', pos); if (e == std::string::npos) e = body.size();
        std::string line = body.substr(pos, e - pos); pos = e + 1;
        std::string m; if (!jsonMessage(line, m)) continue;
        while (!m.empty() && m.back() == ' ') m.pop_back();
        bool add = true; if (!m.empty() && (m[0] == '+' || m[0] == '-')) { add = m[0] == '+'; m = m.substr(1); }
        if (!goodAddr(m)) continue;
        if (!alive.count(m)) order.push_back(m);
        alive[m] = add;
    }
    std::vector<Probe> pr;
    for (int i = (int)order.size() - 1; i >= 0 && pr.size() < 16; i--) if (alive[order[i]]) { Probe p; p.addr = order[i]; pr.push_back(p); }
    probeAll(pr, 3.0);
    std::vector<Entry> res;
    for (auto& p : pr) if (p.ok) res.push_back(p.e);
    std::sort(res.begin(), res.end(), [](const Entry& a, const Entry& b) { return a.players != b.players ? a.players > b.players : a.ping < b.ping; });
    g_list = res; g_err.clear(); g_state = 2;
}

void refresh() {
    if (g_state == 1) return;
    g_state = 1; g_err.clear(); g_list.clear();
    spawnThr(fetchThread, nullptr);
}
int state() { return g_state; }
const std::string& error() { return g_err; }
const std::vector<Entry>& list() { return g_list; }

static void postMsg(const std::string& msg) {
    std::string clean; for (char c : msg) if (isalnum((unsigned char)c) || c == '.' || c == ':' || c == '-' || c == '+') clean += c;
    runCmd(std::string(CURL) + " -s -m 10 -d \"" + clean + "\" \"" + dirUrl() + "\" > " +
#ifdef _WIN32
           "NUL"
#else
           "/dev/null"
#endif
           , 15000);
}
static void postThread(void* p) { std::string* s = (std::string*)p; postMsg(*s); delete s; }
void publish(const std::string& addr) { if (goodAddr(addr)) spawnThr(postThread, new std::string("+" + addr)); }
void unpublish(const std::string& addr) { if (goodAddr(addr)) postMsg("-" + addr); }
}
