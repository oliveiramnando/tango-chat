#ifndef STARTUP_HPP
#define STARTUP_HPP

#include "contacts.hpp"
#include "crypto.hpp"

#include <string>

struct ClientSetup
{
    Identity id;
    Contacts contacts;
    std::string contactsPath;
    std::string chatName;
    int sock = -1;
};

bool startClient(int argc, char* argv[], ClientSetup& setup);
bool closeClient(ClientSetup& setup);

#endif