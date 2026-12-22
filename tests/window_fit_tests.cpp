// Focused tests of the windowed-mode fit: fits are kept, oversized windows shrink by one factor, centring.
#include <cstdio>
#include <cstdlib>
#include <string>

#include "osl_window_fit.h"

namespace {

int g_failures = 0;

#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::printf("FAIL line %d: %s\n", __LINE__, #cond);          \
            ++g_failures;                                                \
        }                                                                \
    } while (0)

struct Area {
    int x, y, w, h;
};

struct Size {
    int w, h;
};

const osl::WindowBorders kBars{31, 1, 1, 1};
const osl::WindowBorders kWin10{31, 8, 8, 8};

osl::WindowFit Fit(int w, int h, osl::WindowBorders borders, const Area& a) {
    return osl::FitWindowToArea(w, h, borders, a.x, a.y, a.w, a.h);
}

// Bug Report OSL-9UM667: 1920x1080 on a 1920x1200 monitor used to open at 1520x855.
void TestReportedCase() {
    for (const int usable_h : {1160, 1152, 1128}) { // 40, 48 and 72 pixel taskbars
        const osl::WindowFit f = Fit(1920, 1080, kWin10, {0, 0, 1920, usable_h});
        CHECK(f.width == 1920 && f.height == 1080);
        CHECK(f.limit == osl::WindowLimit::kNone);
        CHECK(f.x == 0); // only the invisible side frames overhang
        CHECK(f.y == (usable_h - (1080 + 39)) / 2 + 31);
    }
    const osl::WindowFit estimated = Fit(1920, 1080, osl::EstimatedBorders(1.0f), {0, 0, 1920, 1160});
    CHECK(estimated.width == 1920 && estimated.height == 1080);
}

void TestFittingSizeIsKept() {
    CHECK(Fit(1280, 720, kWin10, {0, 0, 1920, 1160}).width == 1280);
    CHECK(Fit(1280, 720, kBars, {0, 0, 3840, 2100}).height == 720);
    const osl::WindowFit exact = Fit(1920, 1000, kBars, {0, 0, 1920, 1032});
    CHECK(exact.width == 1920 && exact.height == 1000 && exact.limit == osl::WindowLimit::kNone);
}

void TestFullHdMonitorShrinksForTaskbarAndTitle() {
    const osl::WindowFit f = Fit(1920, 1080, kWin10, {0, 0, 1920, 1032});
    CHECK(f.width == 1765 && f.height == 993);
    CHECK(f.limit == osl::WindowLimit::kHeight);
    CHECK(f.y - 31 == 0 && f.y + f.height + 8 == 1032);
}

void TestMonitorsAndScales() {
    const Size monitors[] = {{1366, 768}, {1920, 1080}, {1920, 1200}, {2560, 1440}, {3840, 2160}};
    const Size sizes[] = {{1280, 720},  {1600, 900},  {1920, 1080}, {2560, 1440}, {3840, 2160},
                          {1440, 1080}, {1728, 1080}, {2520, 1080}, {5120, 1440}};
    for (const float scale : {1.0f, 1.25f, 1.5f, 2.0f, 2.25f}) {
        const auto scaled = [scale](int value) { return static_cast<int>(value * scale + 0.5f); };
        const osl::WindowBorders real{scaled(31), scaled(8), scaled(8), scaled(8)};
        for (const osl::WindowBorders borders : {real, osl::EstimatedBorders(scale)}) {
            for (const Size& monitor : monitors) {
                const Area a{0, 0, monitor.w, monitor.h - scaled(48)};
                const int extra_h = borders.top + borders.bottom;
                for (const Size& s : sizes) {
                    const osl::WindowFit f = Fit(s.w, s.h, borders, a);
                    if (s.w <= a.w && s.h + extra_h <= a.h) {
                        CHECK(f.width == s.w && f.height == s.h && f.limit == osl::WindowLimit::kNone);
                    } else {
                        CHECK(f.limit != osl::WindowLimit::kNone);
                        CHECK(f.width < s.w && f.height < s.h);
                        CHECK(f.width <= a.w && f.height + extra_h <= a.h);
                        CHECK(f.width == a.w || f.height + extra_h == a.h); // reduced once, no more than needed
                        CHECK(std::abs(static_cast<long long>(f.width) * s.h -
                                       static_cast<long long>(f.height) * s.w) <= (s.w + s.h) / 2);
                    }
                    CHECK(f.x >= a.x && f.x + f.width <= a.x + a.w);
                    CHECK(f.y - borders.top >= a.y && f.y + f.height + borders.bottom <= a.y + a.h);
                    const osl::WindowFit again = Fit(f.width, f.height, borders, a);
                    CHECK(again.width == f.width && again.height == f.height);
                }
            }
        }
    }
}

void TestUltrawideKeepsShape() {
    const osl::WindowFit f = Fit(3440, 1440, kBars, {0, 0, 1920, 1040});
    CHECK(f.width == 1920 && f.limit == osl::WindowLimit::kWidth);
    CHECK(std::abs(f.width * 1440 - f.height * 3440) <= 3440);
    const osl::WindowFit tall = Fit(3440, 1440, kBars, {0, 0, 3840, 700});
    CHECK(tall.height + 32 <= 700 && tall.limit == osl::WindowLimit::kHeight);
    CHECK(std::abs(tall.width * 1440 - tall.height * 3440) <= 3440);
}

void TestEstimatedBorders() {
    CHECK(osl::EstimatedBorders(1.0f).top == 40);
    CHECK(osl::EstimatedBorders(1.25f).top == 50);
    CHECK(osl::EstimatedBorders(1.5f).top == 60);
    CHECK(osl::EstimatedBorders(2.0f).top == 80);
    CHECK(osl::EstimatedBorders(2.25f).top == 90);
    CHECK(osl::EstimatedBorders(0.0f).top == 40);
    const osl::WindowBorders b = osl::EstimatedBorders(1.5f);
    CHECK(b.left == 0 && b.bottom == 0 && b.right == 0);
}

void TestCentring() {
    const osl::WindowFit f = Fit(1280, 720, kBars, {0, 0, 1920, 1040});
    const int outer_w = f.width + 2, outer_h = f.height + 32;
    CHECK(f.x - 1 == (1920 - outer_w) / 2);
    CHECK(f.y - 31 == (1040 - outer_h) / 2);

    // A monitor left of and above the primary has negative origin coordinates.
    const osl::WindowFit n = Fit(1920, 1080, kBars, {-2560, -200, 2560, 1400});
    CHECK(n.x - 1 >= -2560 && n.x + n.width + 1 <= 0);
    CHECK(n.y - 31 >= -200 && n.y + n.height + 1 <= 1200);
    CHECK((n.x - 1) - (-2560) == (2560 - (n.width + 2)) / 2);
}

void TestDegenerateInput() {
    const osl::WindowFit empty_area = Fit(1920, 1080, kBars, {0, 0, 0, 0});
    CHECK(empty_area.width == 1920 && empty_area.height == 1080 && empty_area.limit == osl::WindowLimit::kNone);
    const osl::WindowFit tiny = Fit(1920, 1080, kBars, {0, 0, 100, 20});
    CHECK(tiny.width >= 1 && tiny.height >= 1);
    const osl::WindowFit zero = Fit(0, 0, kBars, {0, 0, 1920, 1040});
    CHECK(zero.width >= 1 && zero.height >= 1);
    const osl::WindowFit negative = Fit(-1920, -1080, kBars, {0, 0, 1920, 1040});
    CHECK(negative.width >= 1 && negative.height >= 1);
}

void TestLimitReasons() {
    CHECK(std::string(osl::WindowLimitReason(osl::WindowLimit::kNone)) == "none");
    CHECK(std::string(osl::WindowLimitReason(osl::WindowLimit::kWidth)) != "none");
    CHECK(std::string(osl::WindowLimitReason(osl::WindowLimit::kHeight)) !=
          osl::WindowLimitReason(osl::WindowLimit::kWidth));
}

} // namespace

int main() {
    TestReportedCase();
    TestFittingSizeIsKept();
    TestFullHdMonitorShrinksForTaskbarAndTitle();
    TestMonitorsAndScales();
    TestUltrawideKeepsShape();
    TestEstimatedBorders();
    TestCentring();
    TestDegenerateInput();
    TestLimitReasons();
    std::printf("%s (%d failures)\n", g_failures ? "FAILED" : "OK", g_failures);
    return g_failures ? 1 : 0;
}
