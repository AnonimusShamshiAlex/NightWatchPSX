// Встроенный сервер: игра сама поднимает сервер в фоновом потоке (кнопка «Создать сервер»).
#pragma once
namespace hostsrv {
bool start(int port, const char* serverName);   // запустить в фоне
void stop();                                    // остановить, закрыть туннель, сохранить мир
void retryWithTunnel();                         // F6: пропустить прямой IP и поднять туннель (bore/pinggy/serveo)
bool listening();                               // порт занят, сервер принимает игроков
const char* error();                            // не пусто, если запуск не удался
const char* address();                          // адрес для друзей (пусто, пока определяется)
const char* info();                             // статус/подсказка (что делается сейчас или что пошло не так)
const char* alt();                              // запасной адрес: VPN (Radmin/Hamachi) или локальная сеть
}
