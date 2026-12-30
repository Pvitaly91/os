# FatFs R0.16 · ChaN

Вихідний [архів R0.16](https://elm-chan.org/fsw/ff/arc/ff16.zip) від 22 липня 2025 року. [Сторінка автора](https://elm-chan.org/fsw/ff/) · [опис виправлень](https://elm-chan.org/fsw/ff/patches.html) · [конфігурація](https://elm-chan.org/fsw/ff/doc/config.html) · [портування](https://elm-chan.org/fsw/ff/doc/appnote.html) · [ліцензія](LICENSE.txt).

## Походження

| Отриманий файл | SHA-256 початкових байтів |
| --- | --- |
| [ff16.zip](https://elm-chan.org/fsw/ff/arc/ff16.zip) | `99F7DC1F7E095356E4A9E3DBE29959090D8B948AFE2BBC5441E52FDF4B85449E` |
| [ff16p1.diff](https://elm-chan.org/fsw/ff/patch/ff16p1.diff) | `7996DDC3135F3D534A8153F7D75D587030E5C8551B003C3B7EE823FFB7FC64BF` |
| [ff16p2.diff](https://elm-chan.org/fsw/ff/patch/ff16p2.diff) | `5CD39F1FC299F0F1DEC9FA1CE544DC0BC048B2F6EB3B8161476ED20F9CF1E290` |

До `source/ff.c` послідовно застосовано [patch-1](ff16p1.diff) від 13 вересня 2025 року та [patch-2](ff16p2.diff) від 10 липня 2026 року. Перед кожним кроком перевірено маркер версії й точний збіг усіх початкових рядків фрагментів. Файли diff збережено для аудиту. Поточний `ff.c` уже має обидві зміни, тому під час збірки вони не накладаються.

- Patch-1 уточнює мінімальний розмір тому й кількість кластерів FAT12 під час розпізнавання та форматування.
- Patch-2 обмежує кількість кластерів exFAT, розмір таблиці FAT і довжину мітки exFAT.

| Стан | SHA-256 |
| --- | --- |
| `ff.c` з архіву | `DBEAE3D7D22DBC070983E31AF897FA5E43D29C726A0A240FE9589FFE2EC0EF1E` |
| `ff.c` після patch-1 | `109F4EEB802E7C7D0006FDB3F80C3C34E9B96BD620F16450AB5E5F5CCCD15028` |
| `ff.c` після patch-2 | `2D6B991A6D2103B7A4F57BA4F6DA350EF33C6AB9E4139E3026EC488FB5C16FF2` |
| `ff.h` | `42920AE4D6080BFC2A72D92A9969B5E94EEAFF070E5E71D90DA9AB6D7D8E158E` |
| `diskio.h` | `1C2B29F53E061C55D43B2E412C3A61320B2621BAC7561A05E275514BAA44785A` |
| `ffunicode.c` | `3F1632C1F1E64B0B683B0D7E51341B9870728F398604869DD8211F1819509A8E` |
| `ffconf.h` після конфігурації | `683AFC47ACC09D3A619A55AA868680E2C599F60E3212D0CF6ED6E201DF175371` |

Єдина проєктна зміна всередині набору вихідних файлів стосується параметрів `ffconf.h`. Використано однобайтову OEM-сторінку 866 для коротких імен і початковий `ffunicode.c`. Код `diskio.c` з прикладу автора не використовується. Реалізація проєкту розміщена в `src/storage`. Вихідні байти з кінцями рядків CRLF збережено через `.gitattributes`.


## OS project patch: case-preserving stat

The local f_stat patch reloads the validated FAT long-name entries before returning FILINFO. It reports the stored name instead of the spelling used in a case-insensitive lookup or an 8.3 alias. exFAT already returns the stored name. Name lookup and name registration are unchanged.

Current ff.c SHA-256: 1E5BE6350EF876C390C72FFC3FEAC34FE822EF23E4CBAB8474FC9DC395FFC210

## OS project patch: file properties timestamps

FF_FS_CRTIME is enabled to expose creation metadata. The local FILINFO extension reads last-access date from FAT and access date/time from exFAT, without updating the filesystem or fabricating missing values. Existing on-disk structures are unchanged. Current source hashes:

- ff.c: 744F8A29385733B3DDB975F4E980129848B9994F739528DC2177010B0EE3204E
- ff.h: 66CEBF6633568033A04DBEE09A46382869A06776C20E37C09066501856B93462
- ffconf.h: 1AB78CA3CA24C449766C4691D193318A3CE1A6FF0CD09D125F864D7B04852E22
