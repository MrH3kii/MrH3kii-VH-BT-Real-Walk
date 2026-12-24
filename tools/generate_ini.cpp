
#include <fstream>
#include <iostream>
#include "core/settings.h"

int main() {
    const fw::Config config{};

    std::ofstream out("VH-BT-Real-Walk.ini", std::ios::binary);
    if (!out) {
        std::cerr << "Nem sikerult megnyitni az INI fajlt.\n";
        return 1;
    }

    out << fw::format_config(config);

    if (!out) {
        std::cerr << "Nem sikerult kiirni az INI fajlt.\n";
        return 1;
    }

    std::cout << "INI sikeresen eloallitva.\n";
    return 0;
}
