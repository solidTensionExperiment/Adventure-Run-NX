// clock_policy_test.cpp - ../platform/clock_policy.h without a console: work is given in MHz, the load follows from the clock.
//   g++ -std=c++17 -I../platform clock_policy_test.cpp -o clock_policy_test && ./clock_policy_test
#include <cmath>
#include <cstdio>
#include <functional>

#include "clock_policy.h"

using bar::nx::ClockGovernor;

namespace {
    int failures = 0;
    void check(bool ok, const char* what) {
        std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
        failures += ok ? 0 : 1;
    }
    struct Run { int up = 0, down = 0; double last_change = 0; };
    // `work(t)`: MHz needed at t seconds, below 0 for a load that cannot be read.
    Run play(ClockGovernor& g, double seconds, bool driving, const std::function<double(double)>& work) {
        Run run;
        for (double t = 0; t < seconds; t += 0.5) {
            const double w = work(t), before = g.mhz();
            if (g.tick(w < 0 ? -1.0 : std::min(1.0, w / before), driving, 0.5)) {
                (g.mhz() > before ? run.up : run.down)++;
                run.last_change = t;
            }
        }
        return run;
    }
    ClockGovernor gpu(double start = 307.2) {
        ClockGovernor g;
        g.reset({307.2, 384.0, 460.8}, start);
        return g;
    }
}

int main() {
    {
        ClockGovernor g = gpu();
        const Run r = play(g, 60, true, [](double) { return 400.0; });
        check(g.mhz() == 460.8 && r.up == 2 && r.last_change < 10, "too much work: up to what it needs, within 10 s");
    }
    {
        ClockGovernor g = gpu();
        const Run r = play(g, 60, true, [](double t) { return t > 10 && t < 11.6 ? 400.0 : 200.0; });
        check(r.up + r.down == 0, "a peak of 1.5 s changes nothing");
    }
    {
        ClockGovernor g = gpu(460.8);
        const Run r = play(g, 40, true, [](double) { return 180.0; });
        check(r.down == 0, "40 s of little work: not yet");
        play(g, 100, true, [](double) { return 180.0; });
        check(g.mhz() == 307.2, "little work for long: down, one at a time");
    }
    {
        ClockGovernor g = gpu(460.8);
        const Run r = play(g, 300, true, [](double) { return 270.0; });
        check(r.down == 1 && r.up == 0 && g.mhz() == 384.0, "not down to a clock that would be nearly full");
    }
    {
        // A minute easy, half a minute hard, for a quarter of an hour in the same race.
        ClockGovernor g = gpu(384.0);
        const Run r = play(g, 900, true, [](double t) { return std::fmod(t, 90.0) < 60.0 ? 170.0 : 370.0; });
        check(r.down == 1 && r.up <= 2 && r.last_change < 100, "to and fro in one race: stays up after the first time");
        play(g, 5, false, [](double) { return 100.0; });
        const Run next = play(g, 60, true, [](double) { return 170.0; });
        check(next.down == 1, "the next race may go down again");
    }
    {
        ClockGovernor g = gpu(460.8);
        const Run r = play(g, 600, false, [](double) { return 60.0; });
        check(r.down == 0, "menus do not lower it: the next race would start too slow");
    }
    {
        ClockGovernor g = gpu(384.0);
        play(g, 5, true, [](double) { return 250.0; });
        g.watch();
        const Run r = play(g, 5, true, [](double) { return 450.0; });
        check(r.up == 1 && r.last_change <= 1.5, "after a change in the options: up within 1.5 s");
        play(g, 60, true, [](double) { return 330.0; });
        check(!g.watching(), "and calm again once it is stable");
    }
    {
        ClockGovernor g = gpu(460.8);
        g.watch();
        const Run r = play(g, 20, true, [](double) { return 180.0; });
        check(r.down == 1, "after a change in the options: down sooner too");
    }
    {
        ClockGovernor g = gpu(460.8);
        const Run r = play(g, 300, true, [](double) { return -1.0; });
        check(r.up + r.down == 0, "a load that cannot be read changes nothing");
    }
    {
        ClockGovernor g = gpu(460.8);
        const Run r = play(g, 300, true, [](double) { return 900.0; });
        check(r.up + r.down == 0, "nothing above the last step");
        g.watch();
        play(g, 60, true, [](double) { return 900.0; });
        check(!g.watching(), "and the close watch ends there as well");
    }
    std::printf(failures == 0 ? "all passed\n" : "%d failed\n", failures);
    return failures == 0 ? 0 : 1;
}
