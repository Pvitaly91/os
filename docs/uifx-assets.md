> Stage 8 update: the fixed 22/44 px icon bitmap atlas described below belongs to the stage 0–7 baseline. Runtime SVG resources and the current contract are documented in [Unified Icons](unified-icons.md). PlutoSVG/PlutoVG can validate the shared SVG sources on the host; the guest uses a bounded vector parser. The old atlas hash is historical.

# Підготовка ресурсів UIFX

Звичайна збірка ОС працює офлайн з [готовим атласом](../src/graphics/uifx_assets.h).
Його підключає лише UIFX.LIB. В ОС немає декодера SVG чи TTF для інтерфейсу.
Виконуваний файл генератора і сторонні бібліотеки залишаються на комп'ютері розробника.

## Зафіксовані входи

| Компонент | Вхід для генератора | Ліцензія |
| --- | --- | --- |
| FreeType 2.15.0 | libfreetype-6.dll з комплекту QEMU x64, SHA-256 `c890a2b7cb1465b1b221124276e2e62f3930352ff6103e8f165fc184d68b989f` | [FreeType Project License](https://github.com/freetype/freetype/blob/VER-2-15-0/docs/FTL.TXT) |
| DejaVu Sans Mono | DejaVuSansMono.ttf, SHA-256 `b4a6c3e4faab8773f4ff761d56451646409f29abedd68f05d38c2df667d3c582` | [Bitstream Vera та зміни DejaVu](../src/graphics/GUI-FONT-LICENSE.txt) |
| PlutoVG | `e37550c3e921957a62b369d9315897c5695ab050` | [MIT](https://github.com/sammycage/plutovg/blob/e37550c3e921957a62b369d9315897c5695ab050/LICENSE) |
| PlutoSVG | `fd8a080b3d0bccc41f1ae708d3785e7f08398a58` | [MIT](https://github.com/sammycage/plutosvg/blob/fd8a080b3d0bccc41f1ae708d3785e7f08398a58/LICENSE) |
| AHEasing | `82d85f7183e207bf4405d427a723a8a85406ddf4` | [Unlicense](https://github.com/warrenm/AHEasing/blob/82d85f7183e207bf4405d427a723a8a85406ddf4/AHEasing/easing.c) |
| Піктограми | [П'ять власних SVG](../assets/icons) | Код проєкту |

The host tool uses FreeType. Portions of this software are copyright © 2026 The FreeType Project (www.freetype.org). All rights reserved.

## Відтворення у Windows x64

Потрібні MSVC v143, Windows SDK, Git, указані шрифт і DLL з її залежностями. Вкажіть повний шлях до DLL, якщо вона поза стандартним каталогом `.tools\qemu`. Для початкового отримання вихідних кодів на підключеному до мережі комп'ютері з кореня репозиторію виконайте

```powershell
.\tools\uifx\bake.ps1 -Fetch
```

Без `-Fetch` генератор використовує локальні вихідні коди в `build\fx-deps\{plutovg,plutosvg,AHEasing}`. Можна передати каталог через `-Dependencies`. Для ізольованої копії поруч з OS-Formats підійде така команда

```powershell
.\tools\uifx\bake.ps1 -FreeTypeDll ..\OS-Formats\.tools\qemu\libfreetype-6.dll
```

Скрипт двічі створює заголовок у `build\ui-bake` та звіряє SHA-256 обох файлів із версією в репозиторії. Тільки `-Update` замінює вихідний заголовок після успішної перевірки повторюваності.

## Формат

- FreeType обробляє 95 друкованих ASCII, 74 кириличні літери з `encode_cyrillic` та U+2019 у вільному слоті `0xFA`. Решту слотів заповнює знак питання. Розмір растру FreeType 14×13 px з легким хінтингом. Клітинка 9×14 px з кроком 9 px. За потреби гліф цілим зміщується всередині клітинки, розмір не змінюється.
- PlutoSVG завантажує окремі SVG. PlutoVG малює маски диска, папки, документа, налаштувань та фото у 22×22 і 44×44, а також кут радіусом 5 px. Растеризатор зберігає покриття 0…255. Колір задає клієнт відповідно до теми.
- AHEasing дає 256 значень CubicEaseOut. Перевіряються монотонність та кінці кривої.
- Сирі дані займають 44 637 байтів, з них 32 256 для гліфів, 12 100 для піктограм, 25 для кута та 256 для кривої. Це розмір масивів без машинного коду, заголовка й вирівнювання модуля.

## Результат перевірки

Генератор перевіряє SHA-256 28 вхідних файлів із [маніфесту](../tools/uifx/dependencies.sha256) після нормалізації CRLF до LF. Він також перевіряє порожній пробіл, резервний гліф і наявність часткового покриття в усіх 169 непорожніх гліфах. Дві послідовні генерації й готовий файл збіглися за SHA-256 `6ed5d1de75ba536a81ed35b80403dc903a38e662288f19b183ec7fcc4d307ad9`. Локальний журнал перевірки з Windows PowerShell збережено в `build\ui-bake\verified.log`. Вихідні коди сторонніх бібліотек на цьому стенді отримано через GitHub за зазначеними ревізіями. Мережевий режим скрипта `-Fetch` окремо не перевірявся.
