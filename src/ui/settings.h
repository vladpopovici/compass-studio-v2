#pragma once

namespace cs {

/// What the user chose under File > Settings; remembered between sessions.
struct Settings {
    enum class Drawing { Automatic, Gpu, Cpu };
    Drawing drawing = Drawing::Automatic;

    static Settings load();
    void save() const;
    bool operator==(const Settings&) const = default;
};

}  // namespace cs
