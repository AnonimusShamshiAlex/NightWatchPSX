#include "net.h"
#include "sock.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace net {
static sock_t S = BAD_SOCK;
static Status st = OFF;
static std::string err, rx, tx;
static int myid = -1; static unsigned wseed = 1234;
static std::vector<Player> plist; static std::vector<Chat> clog; static std::vector<Edit> pend;
static double tConnect = 0, tLastRx = 0, tLastPing = 0, tLastPos = 0;
static std::string hName, hPass; static bool helloSent = false; static int lastKey = -999;
static bool inited = false;

double now() { using namespace std::chrono; return duration_cast<duration<double>>(steady_clock::now().time_since_epoch()).count(); }
Status status() { return st; }
const std::string& error() { return err; }
int myId() { return myid; }
unsigned seed() { return wseed; }
std::vector<Player>& players() { return plist; }
std::vector<Chat>& chat() { return clog; }
static std::vector<Hurt> phurt;
std::vector<Hurt>& hurts() { return phurt; }
std::vector<Edit>& edits() { return pend; }

static std::string clean(std::string s, size_t maxLen) {
    std::string o;
    for (unsigned char c : s) { if (c == '\n' || c == '\r' || c == '\t') c = ' '; if (c >= 32 || c >= 128) o += (char)c; if (o.size() >= maxLen) break; }
    return o;
}
static std::string noSpace(std::string s, size_t maxLen) { s = clean(s, maxLen); for (auto& c : s) if (c == ' ') c = '_'; if (s.empty()) s = "-"; return s; }

static void fail(const std::string& why) {
    if (S != BAD_SOCK) { sock_close(S); S = BAD_SOCK; }
    st = FAILED; err = why; plist.clear();
}
void disconnect() {
    if (S != BAD_SOCK) { sock_close(S); S = BAD_SOCK; }
    st = OFF; err.clear(); rx.clear(); tx.clear(); plist.clear(); pend.clear(); phurt.clear(); clog.clear(); myid = -1; helloSent = false;
}
static void queue(const std::string& line) { if (S != BAD_SOCK && tx.size() < (1u << 20)) tx += line + "\n"; }

void connectTo(const std::string& host, int port, const std::string& name, const std::string& pass) {
    if (!inited) { sock_init(); inited = true; }
    disconnect();
    hName = noSpace(name, 16); hPass = noSpace(pass, 32);
    struct addrinfo hints; memset(&hints, 0, sizeof(hints)); hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr; char ps[16]; snprintf(ps, sizeof ps, "%d", port);
    if (getaddrinfo(host.c_str(), ps, &hints, &res) != 0 || !res) { fail("Не удалось найти адрес сервера: " + host); return; }
    S = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (S == BAD_SOCK) { freeaddrinfo(res); fail("Не удалось создать сокет"); return; }
    sock_nonblock(S);
    int r = connect(S, res->ai_addr, (int)res->ai_addrlen);
    freeaddrinfo(res);
    if (r != 0 && !sock_wouldblock()) { fail("Сервер недоступен (проверьте адрес и порт)"); return; }
    st = CONNECTING; tConnect = now(); tLastRx = tConnect; helloSent = false;
}

static void handle(const std::string& line) {
    char cmd[16] = {0}; if (sscanf(line.c_str(), "%15s", cmd) != 1) return;
    const char* rest = line.c_str() + strlen(cmd); while (*rest == ' ') rest++;
    std::string c = cmd;
    if (c == "WELCOME") { int id; unsigned sd; if (sscanf(rest, "%d %u", &id, &sd) == 2) { myid = id; wseed = sd; st = ONLINE; } }
    else if (c == "ERR") { fail(rest); }
    else if (c == "JOIN") { int id; char nm[64] = {0}; if (sscanf(rest, "%d %63s", &id, nm) == 2) { bool have = false; for (auto& p : plist) if (p.id == id) { p.name = nm; have = true; } if (!have) plist.push_back(Player{ id, nm, -1, 0, 0, 0, 0, 0, 0, now() }); clog.push_back(Chat{ "", std::string(nm) + " вошёл в игру", now(), true }); } }
    else if (c == "LEAVE") { int id; if (sscanf(rest, "%d", &id) == 1) for (size_t i = 0; i < plist.size(); i++) if (plist[i].id == id) { clog.push_back(Chat{ "", plist[i].name + " вышел из игры", now(), true }); plist.erase(plist.begin() + i); break; } }
    else if (c == "POS") {
        int id, key, fl; float x, y, z, yw, pt;
        if (sscanf(rest, "%d %d %f %f %f %f %f %d", &id, &key, &x, &y, &z, &yw, &pt, &fl) == 8) {
            Player* p = nullptr; for (auto& q : plist) if (q.id == id) p = &q;
            if (!p) { plist.push_back(Player{ id, "игрок", key, x, y, z, yw, pt, fl, now() }); p = &plist.back(); }
            p->key = key; p->x = x; p->y = y; p->z = z; p->yaw = yw; p->pitch = pt; p->flags = fl; p->seen = now();
        }
    }
    else if (c == "CHAT") { char nm[64] = {0}; int n = 0; if (sscanf(rest, "%63s %n", nm, &n) >= 1) clog.push_back(Chat{ nm, rest + n, now(), false }); }
    else if (c == "HURT") { int from, dmg; if (sscanf(rest, "%d %d", &from, &dmg) == 2 && dmg > 0 && dmg <= 100) phurt.push_back(Hurt{ from, dmg }); }
    else if (c == "SYS") { clog.push_back(Chat{ "", rest, now(), true }); }
    else if (c == "BLK") { Edit e; if (sscanf(rest, "%d %d %d %d", &e.x, &e.y, &e.z, &e.b) == 4) pend.push_back(e); }
    if (clog.size() > 60) clog.erase(clog.begin(), clog.begin() + (clog.size() - 60));
}

void update() {
    if (S == BAD_SOCK) return;
    double t = now();
    if (st == CONNECTING && !helloSent) {
        fd_set wf, ef; FD_ZERO(&wf); FD_ZERO(&ef); FD_SET(S, &wf); FD_SET(S, &ef); struct timeval tv = { 0, 0 };
        int r = select((int)S + 1, nullptr, &wf, &ef, &tv);
        if (r > 0) {
            int soerr = 0; socklen_t sl = sizeof(soerr); getsockopt(S, SOL_SOCKET, SO_ERROR, (char*)&soerr, &sl);
            if (soerr != 0 || FD_ISSET(S, &ef)) { fail("Сервер недоступен (проверьте адрес, порт и проброс порта)"); return; }
            sock_nodelay(S); queue("HELLO NW1 " + hName + " " + hPass); helloSent = true;
        } else if (t - tConnect > 8.0) { fail("Время ожидания истекло: сервер не отвечает"); return; }
    }
    if (!helloSent) return;
    // отправка
    while (!tx.empty()) {
        int n = (int)send(S, tx.data(), (int)tx.size(), SOCK_NOSIGNAL);
        if (n > 0) tx.erase(0, n); else { if (!sock_wouldblock()) { fail("Соединение разорвано"); return; } break; }
    }
    // приём
    char buf[4096]; bool closed = false;
    for (;;) {
        int n = (int)recv(S, buf, sizeof buf, 0);
        if (n > 0) { rx.append(buf, n); tLastRx = t; if (rx.size() > (1u << 21)) { fail("Слишком много данных от сервера"); return; } }
        else if (n == 0) { closed = true; break; }
        else { if (!sock_wouldblock()) { fail("Соединение разорвано"); return; } break; }
    }
    size_t p;
    while ((p = rx.find('\n')) != std::string::npos) { std::string line = rx.substr(0, p); rx.erase(0, p + 1); if (!line.empty() && line.back() == '\r') line.pop_back(); handle(line); if (st == FAILED) return; }
    if (closed) { fail(st == ONLINE ? "Сервер закрыл соединение" : "Сервер отклонил подключение"); return; }
    if (st == CONNECTING && t - tConnect > 10.0) { fail("Сервер не ответил на приветствие"); return; }
    if (st == ONLINE) {
        if (t - tLastRx > 20.0) { fail("Связь с сервером потеряна"); return; }
        if (t - tLastPing > 4.0) { queue("PING"); tLastPing = t; }
        for (size_t i = 0; i < plist.size();) { if (t - plist[i].seen > 30.0) plist.erase(plist.begin() + i); else i++; }
    }
}

void sendPos(int key, float x, float y, float z, float yaw, float pitch, int flags) {
    if (st != ONLINE) return;
    double t = now(); if (key == lastKey && t - tLastPos < 0.08) return;
    lastKey = key; tLastPos = t;
    char b[160]; snprintf(b, sizeof b, "POS %d %.2f %.2f %.2f %.3f %.3f %d", key, x, y, z, yaw, pitch, flags); queue(b);
}
void sendChat(const std::string& text) { if (st != ONLINE) return; std::string s = clean(text, 200); if (!s.empty()) queue("CHAT " + s); }
void sendHit(int id, int dmg) { if (st != ONLINE || dmg <= 0) return; if (dmg > 60) dmg = 60; queue("HIT " + std::to_string(id) + " " + std::to_string(dmg)); }
void sendKill(int id) { if (st != ONLINE) return; queue("KILL " + std::to_string(id)); }
void sendBlock(int x, int y, int z, int b) { if (st != ONLINE) return; char s[96]; snprintf(s, sizeof s, "BLK %d %d %d %d", x, y, z, b); queue(s); }
}
