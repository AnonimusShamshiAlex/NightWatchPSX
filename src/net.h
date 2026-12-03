// Сетевой слой клиента NightWatch PSX (TCP, текстовый протокол). Без системных заголовков,
// чтобы не конфликтовать с raylib.
#pragma once
#include <string>
#include <vector>

namespace net {
enum Status { OFF = 0, CONNECTING, ONLINE, FAILED };

struct Player { int id; std::string name; int key; float x, y, z, yaw, pitch; int flags; double seen; };
struct Chat { std::string who, text; double t; bool sys; };
struct Edit { int x, y, z, b; };
struct Hurt { int from, dmg; };

void connectTo(const std::string& host, int port, const std::string& name, const std::string& pass);
void disconnect();
void update();                       // вызывать каждый кадр
Status status();
const std::string& error();          // причина, если status()==FAILED
int myId();
unsigned seed();                     // общий seed мира кубов (с сервера)
std::vector<Player>& players();      // остальные игроки
std::vector<Chat>& chat();           // последние сообщения чата
std::vector<Hurt>& hurts();           // попадания по нам от других игроков; вызывающий применяет и очищает
std::vector<Edit>& edits();          // правки блоков от сервера; вызывающий применяет и очищает
double now();

void sendPos(int key, float x, float y, float z, float yaw, float pitch, int flags);
void sendChat(const std::string& text);
void sendBlock(int x, int y, int z, int b);
void sendHit(int targetId, int dmg);   // мы попали в игрока
void sendKill(int attackerId);         // нас убил игрок (для сообщения в чат)
}
