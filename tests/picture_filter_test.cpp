// The picture of a device is reduced for the window: colors and place have to stay, fine detail as well
#include <QImage>

#include <chrono>
#include <cstdio>
#include <cstdlib>

#include "picture_filter.h"

using namespace openremote;

static int failed = 0;
static void Check(const char* what, bool ok) {
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failed;
}

static double Detail(const QImage& img) { // mean difference between neighbors
    double sum = 0;
    for (int y = 0; y < img.height(); ++y)
        for (int x = 1; x < img.width(); ++x) sum += std::abs(qGreen(img.pixel(x, y)) - qGreen(img.pixel(x - 1, y)));
    return sum / (img.height() * (img.width() - 1.0));
}

int main() {
    QImage flat(1920, 1080, QImage::Format_RGB32);
    flat.fill(QColor(12, 130, 251));
    const QImage small = FillSharp(flat, QSize(797, 300));
    bool same = small.size() == QSize(797, 300);
    for (int y = 0; y < small.height(); ++y)
        for (int x = 0; x < small.width(); ++x) same = same && small.pixel(x, y) == qRgb(12, 130, 251);
    Check("one color stays that color up to the edges", same);

    QImage halves(1000, 800, QImage::Format_RGB32); // red left, blue right, the lowest eighth white
    for (int y = 0; y < 800; ++y)
        for (int x = 0; x < 1000; ++x) halves.setPixel(x, y, y >= 700 ? qRgb(255, 255, 255) : x < 500 ? qRgb(200, 0, 0) : qRgb(0, 0, 200));
    const QImage wide = FillSharp(halves, QSize(500, 200)); // shows the middle: rows 200 to 600
    Check("shows the middle of the picture", wide.pixel(20, 195) == qRgb(200, 0, 0) && wide.pixel(480, 5) == qRgb(0, 0, 200) &&
                                                 qRed(wide.pixel(246, 100)) > 180 && qBlue(wide.pixel(253, 100)) > 180);
    const QImage larger = FillSharp(halves, QSize(1500, 1200), 1.06);
    Check("also enlarges", larger.size() == QSize(1500, 1200) && qRed(larger.pixel(100, 100)) == 200 && qBlue(larger.pixel(1400, 100)) == 200);

    // The picture under the mouse grows out of one that has all of what was visible before
    const QImage zoomed = FillSharp(halves, QSize(500, 200), 1.05), with_rest = FillSharp(halves, QSize(500, 200), 1.05, QSize(13, 5));
    Check("the same picture with more around it", with_rest.size() == QSize(526, 210) && with_rest.copy(13, 5, 500, 200) == zoomed);
    const QImage tight = FillSharp(flat, QSize(797, 449), 1.05, QSize(20, 12)); // a little beyond the edge of the picture
    Check("no foreign color at its edge", tight.pixel(0, 0) == qRgb(12, 130, 251) && tight.pixel(836, 472) == qRgb(12, 130, 251));

    QImage fine(1920, 1080, QImage::Format_RGB32); // like foliage or water: detail in every size
    uint32_t s = 1;
    for (int y = 0; y < 1080; ++y)
        for (int x = 0; x < 1920; ++x) {
            s = s * 1664525u + 1013904223u;
            const int v = 90 + static_cast<int>(40 * std::sin(x * 0.9) * std::sin(y * 0.8)) + static_cast<int>(s >> 26);
            fine.setPixel(x, y, qRgb(v, v, v));
        }
    const auto from = std::chrono::steady_clock::now();
    const QImage ours = FillSharp(fine, QSize(797, 300));
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    const QImage qts = fine.scaled(QSize(797, 448), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    printf("      detail %.2f, Qt's own %.2f, took %.0f ms\n", Detail(ours), Detail(qts), ms);
    Check("keeps more detail than averaging blocks", Detail(ours) > Detail(qts) * 1.15);
    Check("nothing in, nothing out", FillSharp(QImage(), QSize(10, 10)).isNull() && FillSharp(flat, QSize(0, 10)).isNull());

    printf(failed ? "%d failed\n" : "all ok\n", failed);
    return failed ? 1 : 0;
}
