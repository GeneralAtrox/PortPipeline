/* Shared command-line spelling. Legacy --fps retains its uncapped 0. */
#pragma once
#include <string.h>
#include "console.h"

static inline unsigned port_parse_hz(const char *s)
{
    if (!s) return 0;
    if (!strcmp(s, "30")) return 30;
    if (!strcmp(s, "50")) return 50;
    if (!strcmp(s, "60")) return 60;
    if (!strcmp(s, "100")) return 100;
    if (!strcmp(s, "120")) return 120;
    if (!strcmp(s, "144")) return 144;
    return 0;
}

/* Whether a 0-ended list of rates has this one. */
static inline int port_rate_listed(const unsigned *rates, unsigned hz)
{
    while (*rates && *rates != hz) ++rates;
    return *rates != 0;
}

/* Return the kit parser's consumed argument count, zero for other options,
 * or -1 for a missing or invalid rate. */
static inline int port_rate_option(PortRates *rates, const char *arg, const char *value)
{
    int sim = !strcmp(arg, "--sim-hz");
    if (!sim && strcmp(arg, "--present-hz")) return 0;
    unsigned hz = port_parse_hz(value);
    if (!hz || (!sim && hz == 100)) return -1;
    if (sim) rates->sim_hz = hz;
    else rates->present_hz = hz;
    return 2;
}

#ifdef __cplusplus
#include <charconv>
#include <vector>
#include <string>

namespace host {
// Preserve order and forward --sim-hz to kits that also parse it (e.g. for
// pacing). Every presenter already consumes --fps. Later settings win.
// sim: the kit's own list for --sim-hz (PortConsole.sim_rates), if it has one.
inline const char *rate_options(std::vector<std::string> &args, PortRates &rates, const unsigned *sim = nullptr)
{
    for (size_t i = 1; i < args.size(); ++i) {
        auto &arg = args[i];
        if (arg == "--present") {
            if (++i == args.size() || (args[i] != "tick" && args[i] != "auto" && args[i] != "off")) return arg.c_str();
            continue;
        }
        if (arg == "--fps" && i + 1 < args.size()) {
            const auto &cap = args[i + 1];
            rates.present_hz = 0;
            std::from_chars(cap.data(), cap.data() + cap.size(), rates.present_hz);
            continue;
        }
        if (arg == "--sim-hz" && i + 1 < args.size() && args[i + 1] == "native")
            args[i + 1] = std::to_string(sim && *sim ? *sim : port_console.tick_hz);
        int used = port_rate_option(&rates, arg.c_str(), i + 1 < args.size() ? args[i + 1].c_str() : nullptr);
        if (used < 0) return arg.c_str();
        if (!used) continue;
        // PAL doubling is opt-in. Keep the old shared set for other kits.
        if (arg == "--sim-hz" && (sim ? !port_rate_listed(sim, rates.sim_hz) : rates.sim_hz == 100))
            return arg.c_str();
        if (arg == "--present-hz") arg = "--fps";
        ++i;
    }
    return nullptr;
}

// "60, 120 or 144"
inline std::string rate_list(const unsigned *rates)
{
    std::string text;
    for (; *rates; ++rates) text += (text.empty() ? "" : rates[1] ? ", " : " or ") + std::to_string(*rates);
    return text;
}
}
#endif
