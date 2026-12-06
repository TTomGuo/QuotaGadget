#include "RenderGraphics.h"
#include <wrl/client.h>
#include <cmath>
#include <numbers>

namespace qg {

using Microsoft::WRL::ComPtr;

void drawGlyph(ID2D1RenderTarget* target, ID2D1Factory* factory, ID2D1SolidColorBrush* brush,
               ID2D1StrokeStyle* stroke, const Item& e) {
    const float x = e.rect.x + e.rect.w / 2, y = e.rect.y + e.rect.h / 2;
    auto line = [&](float x1, float y1, float x2, float y2, float thickness = 1.5f) {
        target->DrawLine({x + x1, y + y1}, {x + x2, y + y2}, brush, thickness, stroke);
    };
    if (e.mark == Mark::Back) {
        line(1.8f, -4.5f, -2.6f, 0);
        line(-2.6f, 0, 1.8f, 4.5f);
    } else if (e.mark == Mark::Close) {
        line(-3, -3, 3, 3);
        line(-3, 3, 3, -3);
    } else if (e.mark == Mark::Check) {
        line(-4.2f, .3f, -1.3f, 3.2f);
        line(-1.3f, 3.2f, 4.4f, -3.0f);
    } else if (e.mark == Mark::Collapse || e.mark == Mark::Expand) {
        const float rise = e.mark == Mark::Collapse ? 2.4f : -2.4f;
        line(-4, rise, 0, -rise);
        line(0, -rise, 4, rise);
    } else if (e.mark == Mark::Grip) {
        for (int i = -1; i <= 1; ++i)
            for (float dx : {-2.0f, 2.0f})
                target->FillEllipse({{x + dx, y + static_cast<float>(i) * 4}, 1, 1}, brush);
    } else {
        ComPtr<ID2D1PathGeometry> path;
        check(factory->CreatePathGeometry(&path));
        ComPtr<ID2D1GeometrySink> sink;
        check(path->Open(&sink));
        const bool arrow = e.mark == Mark::Refresh || e.mark == Mark::Reset;
        const bool eye = e.mark == Mark::Show || e.mark == Mark::Hide;
        if (arrow) {
            sink->BeginFigure({x + 4.8f, y - 2.7f}, D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddArc({{x + 4.7f, y + 3.0f},
                          {5.4f, 5.4f},
                          0,
                          D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                          D2D1_ARC_SIZE_LARGE});
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->BeginFigure({x + 4.9f, y - 5.9f}, D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddLine({x + 4.9f, y - 2.1f});
            sink->AddLine({x + 1.1f, y - 2.1f});
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
        } else if (eye) {
            sink->BeginFigure({x - 5.6f, y}, D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddQuadraticBezier({{x, y - 6.6f}, {x + 5.6f, y}});
            sink->AddQuadraticBezier({{x, y + 6.6f}, {x - 5.6f, y}});
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (e.mark == Mark::Hide) {
                sink->BeginFigure({x - 4.6f, y + 4.2f}, D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddLine({x + 4.6f, y - 4.2f});
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
            }
        } else {
            constexpr float pi = std::numbers::pi_v<float>;
            for (int tooth = 0; tooth < 8; ++tooth) {
                for (int step = 0; step < 4; ++step) {
                    const float angle = (static_cast<float>(tooth) + static_cast<float>(step) / 4) * pi / 4;
                    float radius = (step == 1 || step == 2) ? 6.6f : 5.1f;
                    D2D1_POINT_2F point{x + std::cos(angle) * radius, y + std::sin(angle) * radius};
                    if (tooth == 0 && step == 0)
                        sink->BeginFigure(point, D2D1_FIGURE_BEGIN_HOLLOW);
                    else
                        sink->AddLine(point);
                }
            }
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        }
        check(sink->Close());
        D2D1_MATRIX_3X2_F previous;
        target->GetTransform(&previous);
        const bool transformed = e.angle != 0 || e.mark == Mark::Reset;
        if (transformed) {
            auto transform = D2D1::Matrix3x2F::Rotation(e.angle, {x, y});
            if (e.mark == Mark::Reset)
                transform = D2D1::Matrix3x2F::Scale(-1, 1, {x, y}) * transform;
            target->SetTransform(transform * previous);
        }
        target->DrawGeometry(path.Get(), brush, e.mark == Mark::Gear ? 1.3f : 1.4f, stroke);
        if (eye)
            target->FillEllipse({{x, y}, 1.5f, 1.5f}, brush);
        else if (e.mark == Mark::Gear)
            target->DrawEllipse({{x, y}, 2.2f, 2.2f}, brush, 1.4f);
        if (transformed) target->SetTransform(previous);
    }
}
void drawArc(ID2D1RenderTarget* target, ID2D1Factory* factory, ID2D1SolidColorBrush* brush,
             ID2D1StrokeStyle* roundCaps, const Item& e, bool light) {
    if (e.sweep == 0 || e.radius <= 0) return;
    const float cx = e.rect.x + e.rect.w / 2, cy = e.rect.y + e.rect.h / 2;
    const auto point = [&](float degrees) {
        const auto angle = degrees * std::numbers::pi_v<float> / 180;
        return D2D1::Point2F(cx + e.radius * std::cos(angle), cy + e.radius * std::sin(angle));
    };
    const auto stroke = [&](float start, float sweep, D2D1_COLOR_F color) {
        brush->SetColor(color);
        // A Direct2D arc with coincident endpoints is empty.
        if (std::abs(sweep) >= 359.99f) {
            target->DrawEllipse({{cx, cy}, e.radius, e.radius}, brush, e.size);
            return;
        }
        ComPtr<ID2D1PathGeometry> path;
        check(factory->CreatePathGeometry(&path));
        ComPtr<ID2D1GeometrySink> sink;
        check(path->Open(&sink));
        sink->BeginFigure(point(start), D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddArc({point(start + sweep), {e.radius, e.radius}, 0,
                      sweep > 0 ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                      std::abs(sweep) > 180 ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL});
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        check(sink->Close());
        target->DrawGeometry(path.Get(), brush, e.size, roundCaps);
    };
    const auto degrees = std::abs(e.sweep);
    const auto active = e.fraction > 0 ? std::copysign(std::min(degrees, std::max(.5f, degrees * e.fraction)), e.sweep) : 0;
    if (active != e.sweep)
        stroke(e.angle + active, e.sweep - active, light ? D2D1::ColorF(0x0f172a, .12f) : D2D1::ColorF(0x545463));
    if (active != 0) stroke(e.angle, active, D2D1::ColorF(quotaGradient(light, e.fraction, true)));
}

} // namespace qg
