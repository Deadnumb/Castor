#include "core/protocol/protocol_v2.h"

#include <cstdio>

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    std::fprintf(stdout, "castor-cli protocol=v%u\n", static_cast<unsigned>(castor::protocol::kProtocolVersion));
    return 0;
}
