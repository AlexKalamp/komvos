#include "logic.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace komvos {

Logic::Logic(const Circuit& circuit) : chips_(circuit.chips) {
    for (const Chip& chip : chips_) {
        state_.inputs.emplace_back(chip.inputs.size(), false);
        state_.outputs.emplace_back(chip.outputs.size(), false);
        state_.stored.push_back(0);
        planned_.emplace_back(chip.outputs.size());
        last_.emplace_back(chip.inputs.size(), 0.0);
        first_trace_.push_back(traces_.size());
        for (const auto& input : chip.inputs) traces_.push_back({chip.name, input.pin, false, {}});
        for (const auto& output : chip.outputs) traces_.push_back({chip.name, output.pin, false, {}});
    }
}

// A millionth of the voltages compared, about as much as the solver lets a voltage be off.
double Logic::dead_zone(const Chip::Input& input, const std::vector<double>& volts) const {
    return 1e-6 * std::max({std::abs(volts[input.plus]), std::abs(volts[input.minus]), std::abs(input.up)});
}

double Logic::reached(std::size_t chip, std::size_t pin, double level, double time, const std::vector<double>& volts) const {
    const double before = last_[chip][pin], after = difference(chips_[chip].inputs[pin], volts);
    const double share = before == after ? 1.0 : std::clamp((level - before) / (after - before), 0.0, 1.0);
    return last_time_ + share * (time - last_time_);
}

bool Logic::read(std::size_t chip, std::size_t pin, bool was, const std::vector<double>& volts) const {
    const Chip::Input& input = chips_[chip].inputs[pin];
    const double dead = dead_zone(input, volts);
    const double v = difference(input, volts);
    return was ? !(v < input.down - dead) : v > input.up + dead;
}

void Logic::update_store(std::size_t chip) {
    const std::vector<char>& in = state_.inputs[chip];
    unsigned& stored = state_.stored[chip];
    switch (chips_[chip].kind) {
        case ChipKind::DFlipFlop:
            if (in[2]) stored = 0;
            break;
        case ChipKind::JkFlipFlop:
            if (in[3]) stored = 0;
            break;
        case ChipKind::Counter:
            if (in[1]) stored = 0;
            break;
        case ChipKind::Timer:
            // The trigger pin, below a third of the supply, wins over the threshold pin, above two
            // thirds. A low reset pin wins over both.
            if (!in[2]) stored = 0;
            else if (!in[0]) stored = 1;
            else if (in[1]) stored = 0;
            break;
        default: break;
    }
}

std::vector<char> Logic::wanted(std::size_t chip) const {
    const std::vector<char>& in = state_.inputs[chip];
    const unsigned stored = state_.stored[chip];
    const auto bit = [&](unsigned i) { return static_cast<char>((stored >> i) & 1u); };
    switch (chips_[chip].kind) {
        case ChipKind::Not:
        case ChipKind::Schmitt: return {!in[0]};
        case ChipKind::And: return {in[0] && in[1]};
        case ChipKind::Or: return {in[0] || in[1]};
        case ChipKind::Nand: return {!(in[0] && in[1])};
        case ChipKind::Nor: return {!(in[0] || in[1])};
        case ChipKind::Xor: return {in[0] != in[1]};
        case ChipKind::DFlipFlop:
        case ChipKind::JkFlipFlop: return {bit(0), !bit(0)};
        case ChipKind::Counter: return {bit(0), bit(1), bit(2), bit(3)};
        case ChipKind::Timer: return {bit(0)};
    }
    return {};
}

void Logic::drive(std::size_t chip, Circuit& circuit) const {
    for (std::size_t o = 0; o < chips_[chip].outputs.size(); ++o)
        for (const Chip::Drive& d : chips_[chip].outputs[o].drives) {
            Part& part = circuit.parts[d.part];
            const double value = state_.outputs[chip][o] ? d.when_high : d.when_low;
            if (part.kind == PartKind::Switch) part.value = value;
            else part.waveform = Dc{value};
        }
}

void Logic::set(State state, Circuit& circuit) {
    state_ = std::move(state);
    given_ = true;
    for (std::size_t c = 0; c < chips_.size(); ++c) drive(c, circuit);
}

// First every chip that wants to change does so at once, which takes as many rounds as there are chips in a row.
// Chips that hold each other, as in a latch, can then change together for ever, so go on with one at a time.
Logic::Rest Logic::settle_from(bool high, Circuit& circuit, const std::function<std::optional<std::vector<double>>()>& solve) {
    const State start = state_;
    const std::size_t count = chips_.size();
    for (std::size_t c = 0; c < count; ++c) {
        std::vector<char>& in = state_.inputs[c];
        if (high) std::fill(in.begin(), in.end(), true);
        update_store(c);
        state_.outputs[c] = wanted(c);
        state_.stored[c] = start.stored[c];
        drive(c, circuit);
    }
    // A chain of outputs, each of which waits for the one before.
    const std::size_t together = count + 2, alone = 8 * count + 16;
    std::size_t last = count - 1;
    restless_.clear();
    for (std::size_t round = 0;; ++round) {
        const auto volts = solve();
        if (!volts) return Rest::Failed;
        std::vector<std::size_t> unhappy;
        for (std::size_t c = 0; c < count; ++c) {
            for (std::size_t i = 0; i < chips_[c].inputs.size(); ++i) {
                // An input with a single threshold has nothing to remember, so nothing here depends on where we began.
                const Chip::Input& input = chips_[c].inputs[i];
                state_.inputs[c][i] = input.up == input.down ? difference(input, *volts) > input.up : read(c, i, state_.inputs[c][i], *volts);
            }
            state_.stored[c] = start.stored[c];  // what a voltage did on the way here does not count
            update_store(c);
            if (wanted(c) != state_.outputs[c]) unhappy.push_back(c);
        }
        if (unhappy.empty()) return Rest::Found;
        if (round >= together + alone) return Rest::None;
        if (round >= together) {
            // In turn, so that none is forgotten.
            const auto next = std::find_if(unhappy.begin(), unhappy.end(), [&](std::size_t c) { return c > last; });
            last = next == unhappy.end() ? unhappy.front() : *next;
            unhappy = {last};
            // Those that still move in the second half move for ever.
            if (round >= together + alone / 2 && std::find(restless_.begin(), restless_.end(), chips_[last].name) == restless_.end())
                restless_.push_back(chips_[last].name);
        }
        for (std::size_t c : unhappy) {
            state_.outputs[c] = wanted(c);
            drive(c, circuit);
        }
    }
}

Logic::Rest Logic::settle(Circuit& circuit, const std::function<std::optional<std::vector<double>>()>& solve) {
    const State start = state_;
    const Rest first = settle_from(false, circuit, solve);
    const State one = state_;
    if (first == Rest::Failed || (given_ && first == Rest::Found)) return first;
    const std::vector<std::string> moving = restless_;
    state_ = start;
    const Rest second = settle_from(true, circuit, solve);
    if (second == Rest::Found && first != Rest::Found) return Rest::Found;
    const bool several = second == Rest::Found && state_.outputs != one.outputs;
    restless_ = moving;
    set(one, circuit);
    return several ? Rest::Several : first;
}

std::vector<std::string> Logic::restless() const {
    std::vector<std::string> out;
    for (const Chip& chip : chips_)
        if (std::find(restless_.begin(), restless_.end(), chip.name) != restless_.end()) out.push_back(chip.name);
    return out;
}

double Logic::supply(const Part& output) const {
    const auto it = std::find_if(chips_.begin(), chips_.end(), [&](const Chip& c) { return output.name.starts_with(c.name + "."); });
    return it == chips_.end() ? 0.0 : it->supply;
}

void Logic::begin(double time, const std::vector<double>& volts) {
    last_time_ = time;
    for (std::size_t c = 0; c < chips_.size(); ++c) {
        for (std::size_t i = 0; i < chips_[c].inputs.size(); ++i) last_[c][i] = difference(chips_[c].inputs[i], volts);
        plan(c, time);
    }
    restart_traces();
}

void Logic::restart_traces() {
    for (std::size_t c = 0; c < chips_.size(); ++c) {
        std::size_t t = first_trace_[c];
        for (const auto* pins : {&state_.inputs[c], &state_.outputs[c]})
            for (char high : *pins) {
                traces_[t].first = high;
                traces_[t++].changes.clear();
            }
    }
}

std::optional<Logic::Crossing> Logic::crossing(double time, const std::vector<double>& volts) const {
    std::optional<Crossing> first;
    for (std::size_t c = 0; c < chips_.size(); ++c)
        for (std::size_t i = 0; i < chips_[c].inputs.size(); ++i) {
            const bool was = state_.inputs[c][i];
            if (read(c, i, was, volts) == was) continue;
            const Chip::Input& input = chips_[c].inputs[i];
            const double dead = dead_zone(input, volts);
            const double when = reached(c, i, was ? input.down - dead : input.up + dead, time, volts);
            if (!first) first = {when, chips_[c].delay};
            else first = {std::min(first->time, when), std::min(first->delay, chips_[c].delay)};
        }
    return first;
}

// Plans what the outputs of a chip do about its state now.
void Logic::plan(std::size_t chip, double time) {
    const std::vector<char> goal = wanted(chip);
    for (std::size_t o = 0; o < goal.size(); ++o) {
        Planned& planned = planned_[chip][o];
        if (goal[o] == state_.outputs[chip][o]) planned = {};
        else if (planned.time == std::numeric_limits<double>::infinity()) planned = {time + chips_[chip].delay, goal[o] != 0};
    }
}

void Logic::observe(double time, const std::vector<double>& volts) {
    for (std::size_t c = 0; c < chips_.size(); ++c) {
        const Chip& chip = chips_[c];
        const std::vector<char> before = state_.inputs[c];
        double when = time;
        bool any = false;
        for (std::size_t i = 0; i < chip.inputs.size(); ++i) {
            const double after = difference(chip.inputs[i], volts);
            if (read(c, i, before[i], volts) != (before[i] != 0)) {
                const double crossed = reached(c, i, before[i] ? chip.inputs[i].down : chip.inputs[i].up, time, volts);
                when = std::min(when, crossed);
                any = true;
                state_.inputs[c][i] = !before[i];
                traces_[first_trace_[c] + i].changes.push_back(crossed);
            }
            last_[c][i] = after;
        }
        if (!any) continue;
        // What was at the other inputs just before the clock counts. If they change with it, a real flip-flop has
        // no time to notice either.
        const std::vector<char>& in = state_.inputs[c];
        unsigned& stored = state_.stored[c];
        const auto rose = [&](std::size_t i) { return in[i] && !before[i]; };
        if (chip.kind == ChipKind::DFlipFlop && rose(1)) stored = before[0] ? 1 : 0;
        if (chip.kind == ChipKind::JkFlipFlop && rose(2)) stored = before[0] && before[1] ? 1 - stored : before[0] ? 1 : before[1] ? 0 : stored;
        if (chip.kind == ChipKind::Counter && rose(0)) stored = (stored + 1) % 16;
        update_store(c);
        plan(c, when);
    }
    last_time_ = time;
}

double Logic::next_change() const {
    double next = std::numeric_limits<double>::infinity();
    for (const auto& outputs : planned_)
        for (const Planned& p : outputs) next = std::min(next, p.time);
    return next;
}

bool Logic::make_changes(double until, Circuit& circuit) {
    bool any = false;
    for (std::size_t c = 0; c < chips_.size(); ++c) {
        bool mine = false;
        for (std::size_t o = 0; o < planned_[c].size(); ++o) {
            Planned& planned = planned_[c][o];
            if (planned.time > until) continue;
            state_.outputs[c][o] = planned.high;
            traces_[first_trace_[c] + chips_[c].inputs.size() + o].changes.push_back(planned.time);
            planned = {};
            mine = true;
        }
        if (mine) drive(c, circuit);
        any |= mine;
    }
    return any;
}

Diagnostic no_steady_state(const std::vector<std::string>& chips) {
    std::string names;
    for (const std::string& c : chips) names += (names.empty() ? "" : ", ") + c;
    return {Severity::Error, Code::NoSteadyState,
            "the logic never comes to rest: " + names + (chips.size() == 1 ? " keeps" : " keep") + " switching, as in an oscillator. Use a transient to watch it", 0, chips, {}};
}

}  // namespace komvos
