// SPDX-License-Identifier: GPL-3.0-or-later
#include "app.hpp"
#include <iostream>
#include <stdexcept>

int main(int argc, char** argv) {
    try {
        studio::Arguments args;
        for (int i = 1; i < argc; ++i) {
            const std::string option = argv[i];
            if (option == "--self-test") args.selfTest = true;
            else if ((option == "--screenshot" || option == "--demo") && i + 1 < argc) {
                if (option == "--screenshot") args.screenshot = argv[++i];
                else args.demo = argv[++i];
            } else if (option == "--help") {
                std::cout << "Typst Studio: [--demo file.typ] [--screenshot file.png | --self-test]\n";
                return 0;
            } else throw std::runtime_error("Unknown or incomplete argument: " + option);
        }
        studio::App app(std::move(args));
        return app.run();
    } catch (const std::exception& error) {
        std::cerr << "ERROR: " << error.what() << '\n';
        return 1;
    }
}
