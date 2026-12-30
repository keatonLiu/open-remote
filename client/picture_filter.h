#pragma once

#include <QColorSpace>
#include <QImage>
#include <QRectF>
#include <QSize>

#include <algorithm>
#include <cmath>
#include <vector>

namespace openremote {

// A picture from another computer carries that computer's idea of color. Shown as it is, one from a Mac comes out dark.
inline QImage InScreenColors(QImage img) {
    if (img.colorSpace().isValid() && img.colorSpace() != QColorSpace(QColorSpace::SRgb)) img.convertToColorSpace(QColorSpace(QColorSpace::SRgb));
    return img;
}

// `part` of the picture in the size `to`, reduced with a Lanczos-3 filter as photo programs do. Qt's smooth scaling
// averages blocks of pixels, which costs about a third of the fine detail.
inline QImage ScaleSharp(const QImage& picture, const QRectF& part, const QSize& to) {
    if (picture.isNull() || to.isEmpty() || part.isEmpty()) return {};
    const QImage src = picture.convertToFormat(QImage::Format_RGB32);

    struct Taps { int first = 0; std::vector<float> weights; };
    auto taps_for = [](double from, double length, int count, int available) {
        const double step = length / count, widen = std::max(1.0, step), reach = 3.0 * widen;
        std::vector<Taps> all(static_cast<size_t>(count));
        for (int i = 0; i < count; ++i) {
            const double center = from + (i + 0.5) * step - 0.5;
            Taps& t = all[static_cast<size_t>(i)];
            t.first = std::clamp(static_cast<int>(std::ceil(center - reach)), 0, available - 1);
            const int last = std::clamp(static_cast<int>(std::floor(center + reach)), t.first, available - 1);
            double sum = 0;
            for (int s = t.first; s <= last; ++s) {
                const double x = 3.14159265358979 * (s - center) / widen;
                const double w = std::abs(x) < 1e-9 ? 1.0 : 3.0 * std::sin(x) * std::sin(x / 3.0) / (x * x);
                t.weights.push_back(static_cast<float>(w));
                sum += w;
            }
            for (float& w : t.weights) w = static_cast<float>(w / sum);
        }
        return all;
    };
    const std::vector<Taps> across = taps_for(part.x(), part.width(), to.width(), src.width());
    const std::vector<Taps> down = taps_for(part.y(), part.height(), to.height(), src.height());

    // Only the rows that are needed, each reduced in width first
    const int top = down.front().first;
    const int rows = down.back().first + static_cast<int>(down.back().weights.size()) - top;
    const size_t line = static_cast<size_t>(to.width()) * 4;
    std::vector<float> narrow(line * static_cast<size_t>(rows));
    for (int y = 0; y < rows; ++y) {
        const uchar* in = src.constScanLine(top + y);
        float* out = narrow.data() + line * static_cast<size_t>(y);
        for (const Taps& t : across) {
            const uchar* px = in + static_cast<size_t>(t.first) * 4;
            float c0 = 0, c1 = 0, c2 = 0;
            for (const float w : t.weights) {
                c0 += w * px[0];
                c1 += w * px[1];
                c2 += w * px[2];
                px += 4;
            }
            out[0] = c0;
            out[1] = c1;
            out[2] = c2;
            out[3] = 255.0f;
            out += 4;
        }
    }

    QImage result(to, QImage::Format_RGB32);
    std::vector<float> sum(line);
    for (int y = 0; y < to.height(); ++y) {
        const Taps& t = down[static_cast<size_t>(y)];
        std::fill(sum.begin(), sum.end(), 0.0f);
        const float* in = narrow.data() + line * static_cast<size_t>(t.first - top);
        for (const float w : t.weights) {
            for (size_t i = 0; i < line; ++i) sum[i] += w * in[i];
            in += line;
        }
        uchar* out = result.scanLine(y);
        for (size_t i = 0; i < line; ++i) out[i] = static_cast<uchar>(std::clamp(sum[i] + 0.5f, 0.0f, 255.0f));
    }
    return result;
}

// The middle of the picture, as much as fits the shape of `to`; `zoom` 1.05 shows it 5 % larger. `around` adds that many
// pixels on each side in the same scale, for a picture that is to be moved or made smaller afterwards.
inline QImage FillSharp(const QImage& picture, const QSize& to, double zoom = 1.0, const QSize& around = QSize(0, 0)) {
    if (picture.isNull() || to.isEmpty()) return {};
    const double scale = std::max(static_cast<double>(to.width()) / picture.width(), static_cast<double>(to.height()) / picture.height()) * zoom;
    const QSize all = to + around * 2;
    const QSizeF part(all.width() / scale, all.height() / scale);
    return ScaleSharp(picture, QRectF(QPointF((picture.width() - part.width()) / 2, (picture.height() - part.height()) / 2), part), all);
}

} // namespace openremote
