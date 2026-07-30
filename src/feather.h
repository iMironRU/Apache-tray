#ifndef APACHE_TRAY_FEATHER_H
#define APACHE_TRAY_FEATHER_H

/* Геометрия пера — единственный источник правды для всех иконок:
   и для иконки в трее (рисуется на лету), и для app.ico самого exe
   (генерируется при сборке утилитой tools/makeicon.c). */

#include <windows.h>
#include <math.h>

/* Силуэт пера в нормированных координатах (x, y в пределах 0..1, y — вниз).
   Возвращает 1, если точка внутри фигуры. Перо = тонкий стержень (очин)
   плюс опахало, у которого при достаточном размере видны косые бородки. */
static int feather_hit(double x, double y, int barbs) {
    /* t: 0 — низ (очин), 1 — кончик пера */
    double t = 1.0 - y;
    if (t < 0.0 || t > 1.0) return 0;

    /* изгиб стержня, чтобы кончик уходил вбок и перо не выглядело палкой */
    double cx = 0.40 + 0.17 * sin(t * 1.75);
    double dx = x - cx;
    double adx = fabs(dx);

    /* стержень идёт почти во всю длину */
    if (t > 0.02 && t < 0.97 && adx <= 0.036) return 1;

    /* опахало: расширяется от очина, максимум ниже середины, сходит на нет к кончику */
    const double t0 = 0.20;
    if (t >= t0) {
        double u = (t - t0) / (1.0 - t0);
        double w = 0.25 * sin(3.14159265358979 * pow(u, 0.70));
        /* настоящее перо асимметрично: с одной стороны опахало уже */
        w *= (dx < 0.0) ? 0.68 : 1.08;

        if (adx <= w) {
            /* у кончика прорези не делаем, чтобы он остался острым и цельным */
            if (barbs && adx > 0.05 && u < 0.88) {
                /* косые прорези между бородками: от стержня наружу и вверх,
                   к кончику. У стержня не режем — опахало остаётся «пришитым» */
                double s = t * 7.5 - adx * 3.4;
                if (s - floor(s) > 0.78) return 0;
            }
            return 1;
        }
    }
    return 0;
}

/* Перевести экранные нормированные координаты в систему пера.
   Перо вытянутое и узкое, поэтому наклоняем его по диагонали клетки —
   так оно заполняет квадратную иконку и лучше читается в трее. */
static void to_feather_space(double x, double y, double *fx, double *fy) {
    const double TH = 0.40;   /* наклон, рад (~23°) */
    const double K  = 1.14;   /* небольшое поле вокруг фигуры */

    double ox = (x - 0.5) * K, oy = (y - 0.5) * K;
    double ca = cos(TH), sa = sin(TH);
    *fx = ( ox * ca + oy * sa) + 0.5;
    *fy = (-ox * sa + oy * ca) + 0.5;
}

/* Отрисовать перо в 32-битный BGRA-буфер размером sz x sz.
   premultiplied: 1 — для CreateIconIndirect (там альфа предумноженная),
                  0 — для записи в .ico-файл (там альфа обычная).
   topDown: 1 — строки сверху вниз (DIB для иконки), 0 — снизу вверх (.ico). */
static void render_feather(void *bits, int sz, COLORREF c,
                           int premultiplied, int topDown) {
    BYTE cr = GetRValue(c), cg = GetGValue(c), cb = GetBValue(c);
    BYTE *px = (BYTE *)bits;
    int barbs = (sz >= 24);          /* на мелких размерах бородки превращаются в кашу */
    const int SS = 4;                /* сглаживание: 4x4 выборки на пиксель */

    for (int y = 0; y < sz; ++y) {
        for (int x = 0; x < sz; ++x) {
            int hits = 0;
            for (int sy = 0; sy < SS; ++sy) {
                for (int sx = 0; sx < SS; ++sx) {
                    double fx, fy;
                    to_feather_space((x + (sx + 0.5) / SS) / sz,
                                     (y + (sy + 0.5) / SS) / sz, &fx, &fy);
                    hits += feather_hit(fx, fy, barbs);
                }
            }
            double a = (double)hits / (SS * SS);

            int row = topDown ? y : (sz - 1 - y);
            BYTE *p = px + (row * sz + x) * 4;   /* BGRA */
            double m = premultiplied ? a : 1.0;
            p[0] = (BYTE)(cb * m);
            p[1] = (BYTE)(cg * m);
            p[2] = (BYTE)(cr * m);
            p[3] = (BYTE)(a * 255.0 + 0.5);
        }
    }
}

#endif /* APACHE_TRAY_FEATHER_H */
