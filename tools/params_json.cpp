// Prints the parameter table as JSON (defaults), for the editor's browser preview and docs.
#include <cstdio>

#include "params.hpp"

int main() {
    std::puts(wr::paramsJson(nullptr).c_str());
    return 0;
}
