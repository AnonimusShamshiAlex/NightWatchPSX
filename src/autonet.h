// Автонастройка сервера: внешний IP + автоматическое открытие порта на роутере (UPnP).
// Только для server.cpp. Использует sock.h (Windows / Linux).
#pragma once
#include "sock.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace autonet {

static bool waitSock(sock_t s, bool wr, double sec) {
    fd_set f; FD_ZERO(&f); FD_SET(s, &f);
    struct timeval tv; tv.tv_sec = (long)sec; tv.tv_usec = (long)((sec - (long)sec) * 1e6);
    return select((int)s + 1, wr ? nullptr : &f, wr ? &f : nullptr, nullptr, &tv) > 0;
}

// Один TCP-запрос "отправил -> прочитал всё до закрытия". Пустая строка = ошибка.
static std::string tcpExchange(const std::string& host, int port, const std::string& req, double sec = 4.0) {
    struct addrinfo hints; memset(&hints, 0, sizeof hints); hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr; char ps[16]; snprintf(ps, sizeof ps, "%d", port);
    if (getaddrinfo(host.c_str(), ps, &hints, &res) != 0 || !res) return "";
    sock_t s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == BAD_SOCK) { freeaddrinfo(res); return ""; }
    sock_nonblock(s);
    int r = connect(s, res->ai_addr, (int)res->ai_addrlen); freeaddrinfo(res);
    if (r != 0 && !sock_wouldblock()) { sock_close(s); return ""; }
    if (!waitSock(s, true, sec)) { sock_close(s); return ""; }
    int soerr = 0; socklen_t sl = sizeof soerr; getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&soerr, &sl);
    if (soerr) { sock_close(s); return ""; }
    size_t off = 0;
    while (off < req.size()) {
        int n = (int)send(s, req.data() + off, (int)(req.size() - off), SOCK_NOSIGNAL);
        if (n > 0) off += n; else if (sock_wouldblock()) { if (!waitSock(s, true, sec)) break; } else break;
    }
    std::string out; char buf[2048];
    for (;;) {
        if (!waitSock(s, false, sec)) break;
        int n = (int)recv(s, buf, sizeof buf, 0);
        if (n > 0) { out.append(buf, n); if (out.size() > 200000) break; }
        else if (n == 0) break; else if (!sock_wouldblock()) break;
    }
    sock_close(s); return out;
}

static std::string bodyOf(const std::string& http) { size_t p = http.find("\r\n\r\n"); return p == std::string::npos ? "" : http.substr(p + 4); }
static bool looksLikeIp(const std::string& s) {
    if (s.size() < 7 || s.size() > 15) return false;
    int dots = 0;
    for (char c : s) { if (c == '.') dots++; else if (c < '0' || c > '9') return false; }
    return dots == 3;
}
static std::string trimWs(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ')) s.pop_back();
    size_t i = 0; while (i < s.size() && (s[i] == ' ' || s[i] == '\r' || s[i] == '\n')) i++;
    return s.substr(i);
}

// Внешний (публичный) IP, каким вас видит интернет.
static std::string publicIp() {
    const char* hosts[] = { "api.ipify.org", "icanhazip.com", "checkip.amazonaws.com" };
    for (const char* h : hosts) {
        std::string r = tcpExchange(h, 80, std::string("GET / HTTP/1.1\r\nHost: ") + h + "\r\nUser-Agent: curl/8.0\r\nConnection: close\r\n\r\n", 4.0);
        std::string b = trimWs(bodyOf(r));
        size_t nl = b.find('\n'); if (nl != std::string::npos) b = trimWs(b.substr(0, nl));   // на случай chunked
        if (looksLikeIp(b)) return b;
    }
    return "";
}

// "Серый" адрес (CGNAT / локальный): снаружи до вас не достучаться.
static bool isPrivateIp(const std::string& ip) {
    int a = 0, b = 0; if (sscanf(ip.c_str(), "%d.%d", &a, &b) != 2) return false;
    return a == 10 || a == 127 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168) || (a == 100 && b >= 64 && b <= 127) || (a == 169 && b == 254);
}

struct Upnp {
    bool found = false; std::string host, path, svc, localIp, extIp; int port = 0;
};

static bool splitUrl(const std::string& url, std::string& host, int& port, std::string& path) {
    if (url.compare(0, 7, "http://") != 0) return false;
    std::string rest = url.substr(7); size_t sl = rest.find('/');
    std::string hp = sl == std::string::npos ? rest : rest.substr(0, sl); path = sl == std::string::npos ? "/" : rest.substr(sl);
    size_t c = hp.find(':'); port = 80; host = hp;
    if (c != std::string::npos) { host = hp.substr(0, c); port = atoi(hp.c_str() + c + 1); }
    return !host.empty() && port > 0;
}
static std::string lower(std::string s) { for (auto& c : s) if (c >= 'A' && c <= 'Z') c += 32; return s; }
static std::string tag(const std::string& x, const std::string& name, size_t from = 0, size_t* endPos = nullptr) {
    size_t a = x.find("<" + name + ">", from); if (a == std::string::npos) return "";
    a += name.size() + 2; size_t b = x.find("</" + name + ">", a); if (b == std::string::npos) return "";
    if (endPos) *endPos = b;
    return x.substr(a, b - a);
}

// Ищем роутер по SSDP, берём описание и адрес управления.
static Upnp discover() {
    Upnp u;
    sock_t d = socket(AF_INET, SOCK_DGRAM, 0); if (d == BAD_SOCK) return u;
    struct sockaddr_in to; memset(&to, 0, sizeof to); to.sin_family = AF_INET; to.sin_port = htons(1900); to.sin_addr.s_addr = inet_addr("239.255.255.250");
    const char* sts[] = { "urn:schemas-upnp-org:device:InternetGatewayDevice:1", "upnp:rootdevice", "urn:schemas-upnp-org:device:InternetGatewayDevice:2" };
    std::string location;
    for (int round = 0; round < 2 && location.empty(); round++) for (const char* st : sts) {
        std::string m = std::string("M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\nST: ") + st + "\r\n\r\n";
        sendto(d, m.data(), (int)m.size(), 0, (struct sockaddr*)&to, sizeof to);
        for (int k = 0; k < 4 && location.empty(); k++) {
            if (!waitSock(d, false, 0.6)) break;
            char buf[2048]; int n = (int)recvfrom(d, buf, sizeof buf - 1, 0, nullptr, nullptr); if (n <= 0) break;
            std::string r(buf, n), lr = lower(r); size_t p = lr.find("location:");
            if (p != std::string::npos) { size_t e = r.find("\r\n", p); location = trimWs(r.substr(p + 9, e == std::string::npos ? std::string::npos : e - p - 9)); }
        }
        if (!location.empty()) break;
    }
    sock_close(d);
    if (location.empty()) return u;
    std::string h, p; int pt = 0; if (!splitUrl(location, h, pt, p)) return u;
    std::string xml = bodyOf(tcpExchange(h, pt, "GET " + p + " HTTP/1.1\r\nHost: " + h + ":" + std::to_string(pt) + "\r\nConnection: close\r\n\r\n", 4.0));
    size_t pos = 0;
    for (;;) {
        size_t endT = 0; std::string st = tag(xml, "serviceType", pos, &endT); if (st.empty()) break;
        if (st.find("WANIPConnection") != std::string::npos || st.find("WANPPPConnection") != std::string::npos) {
            std::string ctl = tag(xml, "controlURL", endT); if (ctl.empty()) break;
            u.svc = st; u.host = h; u.port = pt; u.path = ctl;
            if (ctl.compare(0, 7, "http://") == 0) { if (!splitUrl(ctl, u.host, u.port, u.path)) return Upnp(); }
            else if (ctl[0] != '/') u.path = "/" + ctl;
            u.found = true; break;
        }
        pos = endT + 1;
    }
    if (!u.found) return u;
    // локальный адрес ноутбука в сети роутера
    sock_t t = socket(AF_INET, SOCK_DGRAM, 0);
    if (t != BAD_SOCK) {
        struct sockaddr_in ra; memset(&ra, 0, sizeof ra); ra.sin_family = AF_INET; ra.sin_port = htons((unsigned short)u.port); ra.sin_addr.s_addr = inet_addr(u.host.c_str());
        if (connect(t, (struct sockaddr*)&ra, sizeof ra) == 0) { struct sockaddr_in la; socklen_t ll = sizeof la; if (getsockname(t, (struct sockaddr*)&la, &ll) == 0) u.localIp = inet_ntoa(la.sin_addr); }
        sock_close(t);
    }
    return u;
}

static std::string soap(const Upnp& u, const std::string& action, const std::string& args) {
    std::string body = "<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:" + action + " xmlns:u=\"" + u.svc + "\">" + args + "</u:" + action + "></s:Body></s:Envelope>";
    std::string req = "POST " + u.path + " HTTP/1.1\r\nHost: " + u.host + ":" + std::to_string(u.port) + "\r\nContent-Type: text/xml; charset=\"utf-8\"\r\nSOAPAction: \"" + u.svc + "#" + action + "\"\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    return tcpExchange(u.host, u.port, req, 5.0);
}
static bool ok200(const std::string& r) { return r.compare(0, 12, "HTTP/1.1 200") == 0 || r.compare(0, 12, "HTTP/1.0 200") == 0; }

// Открыть TCP-порт на роутере. true = получилось.
static bool openPort(Upnp& u, int port) {
    if (!u.found || u.localIp.empty()) return false;
    std::string ext = tag(soap(u, "GetExternalIPAddress", ""), "NewExternalIPAddress"); if (looksLikeIp(ext)) u.extIp = ext;
    for (const char* lease : { "0", "86400" }) {
        std::string a = "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + std::to_string(port) + "</NewExternalPort><NewProtocol>TCP</NewProtocol><NewInternalPort>" + std::to_string(port) +
            "</NewInternalPort><NewInternalClient>" + u.localIp + "</NewInternalClient><NewEnabled>1</NewEnabled><NewPortMappingDescription>NightWatch PSX</NewPortMappingDescription><NewLeaseDuration>" + lease + "</NewLeaseDuration>";
        if (ok200(soap(u, "AddPortMapping", a))) return true;
    }
    return false;
}
static void closePort(Upnp& u, int port) {
    if (!u.found) return;
    soap(u, "DeletePortMapping", "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + std::to_string(port) + "</NewExternalPort><NewProtocol>TCP</NewProtocol>");
}
}
