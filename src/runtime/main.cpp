#include "core/protocol/protocol_v2.h"

#include <cstdio>

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    const std::string ep = castor::protocol::defaultLocalIpcEndpoint();
    std::fprintf(stdout, "castor-runtime endpoint=%s\n", ep.c_str());
    return 0;
}
