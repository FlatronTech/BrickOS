# BrickOS

Nowoczesny, modułowy system operacyjny z interfejsem graficznym (GUI), inspirowany klasycznymi systemami Windows (9x/2000/XP).

## Architektura

- **Bootloader:** GRUB 2.16 (obsługa standardu Multiboot / Multiboot2, moduły kernel.elf oraz ramdisk.img)
- **Kernel:** Napisany w czystym C (`kernel/`), freestanding, uruchamiany pod adresem 1MB (`0x100000`), sterowniki sprzętowe (VESA / BGA / VMware SVGA-II, PS/2 klawiatura i mysz, FAT12/16, menedżer okien WM)
- **Środowisko użytkownika:** Napisane w C++ (`userspace/`), obiektowe aplikacje z modułowym API (`brick_api.hpp` / `apps.hpp`), kompilowane z flagami `-fno-exceptions -fno-rtti`
- **Assety i Konfiguracja:** Wyodrębnione do dedykowanych katalogów (`assets/`, `config/`)
- **Narzędzia:** Dedykowane skrypty i programy pomocnicze w `tools/`

## Struktura katalogów

```text
BrickOS/
├── boot/
│   └── grub/
│       └── grub.cfg           # Konfiguracja menu startowego GRUB
├── kernel/
│   ├── boot/
│   │   ├── entry.asm          # Punkt wejścia Multiboot w asemblerze
│   │   └── multiboot.h        # Definicje struktur nagłówka Multiboot
│   ├── core/
│   │   ├── kernel.c           # Inicjalizacja jądra, IDT, PIC, pętla główna
│   │   ├── kernel.h           # Główne typy i interfejsy kernela
│   │   ├── string.c           # Funkcje łańcuchowe i pomocnicze pamięci
│   │   └── string.h
│   ├── drivers/
│   │   ├── drv_display.c / .h # Sterownik graficzny (VESA / BGA / SVGA-II)
│   │   ├── drv_keyboard.c / .h# Sterownik klawiatury PS/2
│   │   ├── drv_mouse.c / .h   # Sterownik myszy PS/2
│   │   └── fat.c / fat.h      # Sterownik systemu plików FAT12 / FAT16
│   ├── gui/
│   │   ├── gui.c / gui.h      # Prymitywy graficzne (linie, prostokąty, tekst, przyciski)
│   │   └── wm.c / wm.h        # Menedżer okien, pulpit, menu start, animacja bootowania
│   └── linker.ld              # Skrypt linkera ELF32 (baza 1MB)
├── userspace/
│   ├── apps/                  # Aplikacje użytkownika w C++ (*.cpp, *.hpp)
│   │   ├── app_paint.cpp
│   │   ├── app_notepad.cpp
│   │   ├── app_calc.cpp
│   │   ├── app_terminal.cpp
│   │   ├── app_explorer.cpp
│   │   ├── app_ctrlpanel.cpp
│   │   ├── app_taskmgr.cpp
│   │   ├── app_sysinfo.cpp
│   │   ├── app_welcome.cpp
│   │   ├── app_bmpview.cpp
│   │   ├── app_fileprops.cpp
│   │   ├── app_saveas.cpp
│   │   └── apps.hpp           # Wspólny nagłówek eksportowy aplikacji
│   └── include/
│       └── brick_api.hpp      # C++ API środowiska graficznego BrickOS
├── config/                    # Pliki sterowników i konfiguracji (.inf)
├── assets/                    # Czcionki (.fon, .bin) i grafiki (.bmp)
├── tools/                     # Narzędzia budowania (mkramdisk, mkgrubdisk, build_font)
├── grub-2.16/                 # Binaria i moduły bootloadera GRUB
├── legacy/                    # Zarchiwizowane stare pliki sprzed przebudowy
└── makefile                   # Główny zautomatyzowany skrypt kompilacji
```

## Kompilacja

Wymagane narzędzia: `gcc`, `g++` (i686-w64-mingw32), `nasm`, `make`.

```bash
make clean
make all
```

Wynikiem budowania jest gotowy obraz bootowalny: `brickos.img` oraz `kernel.elf`.
