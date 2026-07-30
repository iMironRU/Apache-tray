/* Генератор app.ico для Apache Tray.
   Рисует то же перо, что и иконка в трее (общий src/feather.h), в несколько
   размеров и собирает многоразмерный .ico. Запускается при сборке. */

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/feather.h"

/* цвет иконки exe — тот же зелёный, что и у «работает» в трее */
#define ICON_COLOR RGB(0x2F, 0x9E, 0x44)

static const int SIZES[] = { 16, 20, 24, 32, 48, 64 };
#define NSIZES ((int)(sizeof(SIZES) / sizeof(SIZES[0])))

#pragma pack(push, 1)
typedef struct {
    WORD reserved, type, count;
} IcoHeader;

typedef struct {
    BYTE  width, height, colors, reserved;
    WORD  planes, bitCount;
    DWORD bytesInRes, imageOffset;
} IcoEntry;
#pragma pack(pop)

int main(int argc, char **argv) {
    const char *outPath = (argc > 1) ? argv[1] : "app.ico";

    BYTE  *images[NSIZES];
    DWORD  sizes[NSIZES];

    for (int i = 0; i < NSIZES; ++i) {
        int sz = SIZES[i];

        /* строка AND-маски выравнивается на 4 байта */
        int maskStride = ((sz + 31) / 32) * 4;
        DWORD xorBytes  = (DWORD)sz * sz * 4;
        DWORD andBytes  = (DWORD)maskStride * sz;
        DWORD total     = sizeof(BITMAPINFOHEADER) + xorBytes + andBytes;

        BYTE *buf = (BYTE *)calloc(1, total);
        if (!buf) { fprintf(stderr, "нет памяти\n"); return 1; }

        BITMAPINFOHEADER *bih = (BITMAPINFOHEADER *)buf;
        bih->biSize     = sizeof(BITMAPINFOHEADER);
        bih->biWidth    = sz;
        bih->biHeight   = sz * 2;      /* XOR + AND, как требует формат ico */
        bih->biPlanes   = 1;
        bih->biBitCount = 32;
        bih->biCompression = BI_RGB;
        bih->biSizeImage   = xorBytes;

        /* пиксели: обычная (непредумноженная) альфа, строки снизу вверх */
        render_feather(buf + sizeof(BITMAPINFOHEADER), sz, ICON_COLOR, 0, 0);

        /* AND-маска остаётся нулевой — прозрачность несёт альфа-канал */

        images[i] = buf;
        sizes[i]  = total;
    }

    FILE *f = fopen(outPath, "wb");
    if (!f) { fprintf(stderr, "не удалось создать %s\n", outPath); return 1; }

    IcoHeader hdr = { 0, 1, (WORD)NSIZES };
    fwrite(&hdr, sizeof(hdr), 1, f);

    DWORD offset = sizeof(IcoHeader) + sizeof(IcoEntry) * NSIZES;
    for (int i = 0; i < NSIZES; ++i) {
        IcoEntry e;
        memset(&e, 0, sizeof(e));
        e.width       = (BYTE)(SIZES[i] == 256 ? 0 : SIZES[i]);
        e.height      = (BYTE)(SIZES[i] == 256 ? 0 : SIZES[i]);
        e.planes      = 1;
        e.bitCount    = 32;
        e.bytesInRes  = sizes[i];
        e.imageOffset = offset;
        fwrite(&e, sizeof(e), 1, f);
        offset += sizes[i];
    }

    for (int i = 0; i < NSIZES; ++i) {
        fwrite(images[i], 1, sizes[i], f);
        free(images[i]);
    }

    fclose(f);
    printf("%s: %d размеров\n", outPath, NSIZES);
    return 0;
}
