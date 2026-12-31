#include "css_easing.h"
#include <litehtml/css_parser.h>
#include <litehtml/html.h>

#include <algorithm>
#include <cmath>

namespace litehtml {
namespace {
bool number(const css_token& t) { return t.type == NUMBER && std::isfinite(t.n.number); }

double bezier(double x, double x1, double y1, double x2, double y2) {
    if (x < 0) return x * (x1 > 0 ? y1 / x1 : x2 > 0 ? y2 / x2 : 0);
    if (x > 1) return 1 + (x - 1) * (x2 < 1 ? (1-y2) / (1-x2) : x1 < 1 ? (1-y1) / (1-x1) : 0);
    if (x == 0 || x == 1) return x;
    auto cubic = [](double t, double a, double b) {
        double u = 1 - t;
        return t * (3*u*u*a + t * (3*u*b + t));
    };
    double lo = 0, hi = 1;
    for (int i = 0; i < 40; ++i) {
        double t = (lo + hi) * .5;
        if (cubic(t, x1, x2) < x) lo = t;
        else hi = t;
    }
    return cubic((lo + hi) * .5, y1, y2);
}

// Resolve missing input progress between explicit stops. Coincident positions
// form a discontinuity, and the last stop wins exactly at that position.
std::optional<double> linear(const css_token_vector& args, double x) {
    struct Point { double x, y; };
    std::vector<Point> points;
    double largest = -INFINITY;
    for (const auto& stop : parse_comma_separated_list(args)) {
        double output = NAN, pos[2];
        int n = 0;
        for (const auto& t : stop) {
            if (number(t) && std::isnan(output) && (!n || &t == &stop.back())) output = t.n.number;
            else if (t.type == PERCENTAGE && std::isfinite(t.n.number) && n < 2) pos[n++] = t.n.number / 100.;
            else return {};
        }
        if (std::isnan(output)) return {};
        if (!n && points.empty()) pos[n++] = 0;
        if (!n) points.push_back({NAN, output});
        for (int i = 0; i < n; ++i) {
            largest = std::max(largest, pos[i]);
            points.push_back({largest, output});
        }
    }
    if (points.size() < 2) return {};
    if (std::isnan(points.back().x)) points.back().x = std::max(1., largest);
    size_t a = 0;
    for (size_t b = 1; b < points.size(); ++b) {
        if (std::isnan(points[b].x)) continue;
        for (size_t i = a + 1; i < b; ++i)
            points[i].x = points[a].x + (points[b].x - points[a].x) * double(i-a) / double(b-a);
        a = b;
    }
    size_t i = 1;
    while (i + 1 < points.size() && points[i].x <= x) ++i;
    auto p = points[i - 1], q = points[i];
    if (p.x == q.x) return x < p.x ? p.y : q.y;
    return p.y + (x - p.x) * (q.y - p.y) / (q.x - p.x);
}
}

std::optional<double> sample_easing(const css_token& token, double x) {
    if (!std::isfinite(x)) return {};
    const auto id = token.ident();
    if (id == "linear") return x;
    if (id == "ease") return bezier(x, .25, .1, .25, 1);
    if (id == "ease-in") return bezier(x, .42, 0, 1, 1);
    if (id == "ease-out") return bezier(x, 0, 0, .58, 1);
    if (id == "ease-in-out") return bezier(x, .42, 0, .58, 1);
    double n = 1;
    std::string jump;
    if (id == "step-start") jump = "start";
    else if (id == "step-end") jump = "end";
    else {
        if (token.type != CV_FUNCTION) return {};
        const auto name = lowcase(token.name());
        const auto& a = token.value;
        if (name == "linear") return linear(a, x);
        if (name == "cubic-bezier") {
            if (a.size() != 7 || a[1].type != COMMA || a[3].type != COMMA || a[5].type != COMMA ||
                !number(a[0]) || !number(a[2]) || !number(a[4]) || !number(a[6]) ||
                a[0].n.number < 0 || a[0].n.number > 1 || a[4].n.number < 0 || a[4].n.number > 1) return {};
            return bezier(x, a[0].n.number, a[2].n.number, a[4].n.number, a[6].n.number);
        }
        if (name != "steps" || (a.size() != 1 && (a.size() != 3 || a[1].type != COMMA)) ||
            !number(a[0]) || a[0].n.number_type != css_number_integer || a[0].n.number < 1) return {};
        n = a[0].n.number;
        jump = a.size() == 1 ? "end" : a[2].ident();
        if (!is_one_of(jump, "start", "end", "jump-start", "jump-end", "jump-both", "jump-none")) return {};
        if (jump == "jump-none" && n < 2) return {};
    }
    const double jumps = n + (jump == "jump-both") - (jump == "jump-none");
    double step = std::floor(n*x) + is_one_of(jump, "start", "jump-start", "jump-both");
    if (x >= 0) step = std::max(step, 0.);
    if (x <= 1) step = std::min(step, jumps);
    return step / jumps;
}
}
