# Dijkstra Pathfinding Visualizer (C / Linux)

Program bahasa C ringkas (~415 baris, **tanpa library eksternal**) yang memvisualisasikan cara kerja **Algoritma Dijkstra** pada grid berbobot secara live di terminal, lengkap dengan panel inspektor internal.

## Fitur Utama
- **Zero External Dependencies**: Cukup `gcc` standar Linux (POSIX `termios`, `select`, `signal`, ANSI escape codes) dan mendukung Windows MinGW (`#ifdef _WIN32`) untuk pengetesan lokal.
- **Implementasi Dijkstra Sederhana (`dist[][]` Array Scan)**: Mudah dijelaskan baris demi baris (Pick node `dist[][]` terkecil -> Relax 4 tetangga -> Rekonstruksi jalur).
- **2 Peta Pilihan**:
  1. **Jebakan Lumpur** — jalan lurus penuh lumpur (`~`, cost=5 -> total 60), sehingga Dijkstra memilih memutar lewat jalan bersih (`.`, cost=1 -> optimal cost=22).
  2. **Labirin Berbobot** — labirin bercabang dengan jalan buntu & lumpur (optimal cost=38).
- **Panel Inspektor Live**: Menampilkan node aktif `(r, c)`, nilai `dist`, jumlah node `Visited`/`Open`, **Top 4 Open Node** dengan `dist` terkecil, dan trace operasi (`PICK`, `RELAX`).
- **Kontrol Keyboard Live**: `Space` (Pause/Play), `N` (Step manual), `+`/`-` (Speed), `S` (Skip), `Q`/`Ctrl+C` (Keluar aman).

## Cara Compile & Run di Linux

```bash
make                  # atau: gcc -std=c11 -O2 -Wall -Wextra -Wpedantic pathfinder.c -o pathfinder
./pathfinder          # buka menu pilih peta 1 atau 2
./pathfinder --test   # jalankan self-test verifikasi otomatis
```

## Cara Coba di Windows (MinGW GCC)

```powershell
gcc -std=c11 -O2 -Wall -Wextra -Wpedantic pathfinder.c -o pathfinder.exe
.\pathfinder.exe
```

## Argumen CLI
```bash
./pathfinder --map 1            # langsung jalankan Peta 1 (Jebakan Lumpur)
./pathfinder --map 2 --no-anim  # langsung tampilkan hasil akhir Peta 2
./pathfinder --test             # verifikasi otomatis Peta 1 & Peta 2
```
