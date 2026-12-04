УСТАНОВЩИК NightWatch PSX
=========================
1. Соберите игру: build.bat (получатся NightWatch_PSX.exe и NightWatch_Server.exe).
2. Установите Inno Setup 6: https://jrsoftware.org/isdl.php
3. Откройте installer\NightWatch_Setup.iss в блокноте и поправьте блок "Настройте под себя":
   ServerAddr, RadminNet, RadminPass, ZtNetwork.
4. Запустите installer\build_installer.bat -> installer\output\NightWatch_PSX_Setup.exe

Что делает установщик: ставит игру в Program Files, ярлык на рабочий стол и в Пуск,
деинсталлятор, адрес сервера по умолчанию, по желанию сервер + правило брандмауэра,
по выбору скачивает и ставит VPN (ZeroTier или Radmin).

ZeroTier (полностью автоматически): создайте сеть на my.zerotier.com, Access Control = Public,
впишите Network ID в ZtNetwork, а в ServerAddr - ZeroTier-IP вашего ноутбука с портом 7777.
Radmin VPN: ставится тихо, но войти в сеть автоматически нельзя - установщик покажет имя сети и пароль.

"Не вирус" для Windows: SmartScreen/антивирусы доверяют только подписанным файлам с репутацией.
 - Подпишите установщик и exe сертификатом: set NW_PFX=cert.pfx и NW_PFX_PASS=пароль перед build_installer.bat
   (для exe игры - signtool sign отдельно до сборки установщика).
 - Бесплатный вариант для open-source: SignPath Foundation (нужен публичный репозиторий).
 - Ложные срабатывания отправляйте на https://www.microsoft.com/wdsi/filesubmission
 - Раздавайте через GitHub Releases / itch.io, а не через файлообменники.
