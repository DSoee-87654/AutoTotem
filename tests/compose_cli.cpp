// compose_cli <pack path> <file>: prints the composed layout. Exit code 3 when the file is left alone.
#include "core/UiComposer.hpp"
#include <fstream>
#include <iostream>
#include <iterator>
int main(int argc, char** argv) {
    if (argc != 3) return 2;
    std::ifstream in(argv[2], std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    livereroll::ComposeReport r;
    const auto out = livereroll::composeLayout(argv[1], text, &r);
    if (!out) return 3;
    std::cerr << r.insideButton << r.freeButton << r.readable << '\n';
    std::cout << *out;
}
