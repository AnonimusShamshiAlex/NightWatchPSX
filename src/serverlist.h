// Список серверов («как в CS»): серверы публикуют свой адрес в общем бесплатном каталоге (ntfy.sh, регистрация не нужна),
// клиент забирает адреса и сам проверяет каждый (имя, игроки, пинг) запросом INFO. Мёртвые и выдуманные адреса отсеиваются.
// Нужен curl (curl.exe есть в Windows 10/11). Без системных заголовков, чтобы не конфликтовать с raylib.
#pragma once
#include <string>
#include <vector>

namespace slist {
struct Entry { std::string name, addr; int players = 0, maxp = 0, ping = 0; bool vpn = false; };

void refresh();                       // запустить обновление в фоне
int state();                          // 0 — не запускали, 1 — идёт поиск, 2 — готово, 3 — ошибка
const std::string& error();           // причина ошибки (state == 3)
const std::vector<Entry>& list();     // результат (читать, когда state == 2)

void publish(const std::string& addr);          // сервер: «я здесь» (в фоне)
void unpublish(const std::string& addr);        // сервер: «я выключился» (ждёт до 5 с)
}
