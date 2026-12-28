# Unified Window Surface API (v31)

> v32: [Zero-Copy Surface Compositor](zero-copy-compositor.md) replaces normal client upload with direct-source composition. The v31 contract and fallback remain described below.
> v33: [System Surface API](system-surfaces.md) extends the same surface contract to Shell and Taskbar. The Shell/Taskbar limitations in the original v31 description are historical.


## Архітектура

FILES.APP, EDITOR.APP і WINDOW.APP (Sketch) користуються одним syscall ABI 16 та спільним менеджером поверхонь. GDI.LIB v2 малює у Ring 3 у компактний XRGB8888-буфер клієнтської області. GUI.LIB залишається бібліотекою віджетів. WINMGR.APP визначає геометрію, фокус, порядок і видимість; DISPLAY.APP визначає план композиції; ядро перевіряє права, керує Shared Memory, зберігає довірені декорації та виконує передачу пікселів у драйвер.

```text
APP (Ring 3) -> GDI.LIB / GUI.LIB -> Shared Memory (client pixels)
                                    |
                                    v SurfaceSubmit(damage)
                       Kernel surface broker (validation)
                                    |
                                    v stride upload
                       Retained window plane (trusted)
                                    |
                      DISPLAY.APP composition plan -> driver -> screen
```

## Контракт

| Syscall | Операція |
| --- | --- |
| 0x1000 SurfaceAcquire | window=0 для власного документа, інакше власний Window handle. Повертає token, user VA, bytes, width, height, stride (у пікселях). Повторне отримання тієї самої геометрії перевикористовує буфер. |
| 0x1001 SurfaceSubmit | window, token, width, height, x, y, w, h. Координати відносно клієнтської області. Перший commit після виділення/resize або повного DocBegin має охопити всю поверхню. |
| 0x1002 SurfaceRelease | window, token. Звільняє mapping і backing тільки для власника. Закриття вікна або завершення/аварія процесу робить це автоматично. |
| 0x1003 SurfaceFont | Копіює атлас 256×10 байтів з драйвера для еквівалентного локального рендерингу тексту (зокрема кирилиці). |

Формат `0x00RRGGBB`, 4 байти/піксель, stride=width. Площа обмежена SharedMaxBytes та геометрією вікна. Token — унікальний протягом завантаження ОС ідентифікатор об'єкта, а не фізична адреса. Старий token після resize не дійсний. Приватні surface-об'єкти недоступні через загальний SharedGrant/Map/Info/Unmap/Close. Перевіряються поточний PID, capability Surfaces, handle вікна, відповідність розмірів token, права мапінгу, діапазони damage; raw pointer для upload не приймається.

GDI.LIB v2: `surfaceAt` зв'язує компактну поверхню з логічним початком координат, `damage` повертає і скидає bounding rectangle змінених пікселів, `fontRows` приймає атлас. Зміна координат вікна не змінює розмір Shared Memory. Sketch зберігає перетин старих і нових розмірів; Files/Editor виконують повний redraw після resize. Текстові програми не виділяють графічних поверхонь.

## Пам'ять і сумісність

* Поверхня займає width × height × 4, округлено до сторінок по 4 КіБ. Не створюється додатковий повноекранний framebuffer.
* Для документів використовується Shared Memory лише з керованим retained-вікном та достатньою RAM: не менше 4096 КіБ у керованому пулі, щонайменше 768 КіБ запасу після виділення та достатній contiguous block. Якщо немає ресурсу, зберігається legacy DocDraw (прямо або в retained cache). Старий WindowPresent також зберігається для сумісності.
* Shared Memory прибирає syscall на кожен примітив малювання для активної surface; частковий commit оновлює лише damage. Files/Editor при повному перемальовуванні публікують всю клієнтську область; діалоги і Sketch можуть публікувати часткові ділянки. Це не повний zero-copy: копія client -> retained plane потрібна для ізоляції та стабільного зображення після переміщення/перекриття. VRAM не мапиться у процеси.
* Shell, Taskbar, Settings поки використовують наявні інтерфейси. Текстовий режим та legacy direct path не потребують нового буфера. Підтримується одна поверхня на власне вікно; compositing policy не переносилася повторно.

## Тести

Host: перевірка bounds damage, арифметики розмірів, приватного Shared-об'єкта та GDI clipping/dirty rectangle.
Guest: Sketch перевіряє заборону стороннього window handle, generic Shared-операцій над surface, неповного першого commit, виходу за межі; QEMU перевіряє повні й часткові commit, низьку RAM, незалежні вікна, resize, fault/close та нуль витоків Shared Memory / VMM / physical pages.

Запуск: `run.cmd -Test -NoBuild` (після збірки).
