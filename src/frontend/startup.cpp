#include "startup.hpp"

#include <iostream>
#include <unistd.h>
#include <cstring>
#include <vector>
#include <array>
#include <filesystem>
#include <csignal>

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include <sodium.h>

#include "net.hpp"
#include "util.hpp"

using namespace std;

namespace
{

bool prepareProfileDir(const string& profile, string& dir)
{
    dir = "profiles/" + profile;

    error_code ec;
    filesystem::create_directories(dir, ec);
    if (ec)
    {
        return false;
    }

    filesystem::permissions(dir, filesystem::perms::owner_all, filesystem::perm_options::replace, ec);
    return !ec;
}

// undo whatever was set up so far
bool fail(ClientSetup& setup)
{
    closeClient(setup);
    return false;
}

}

bool startClient(int argc, char* argv[], ClientSetup& setup)
{
    signal(SIGPIPE, SIG_IGN); // ignore SIGPIPE signal to prevent abrupt termination

    if (sodium_init() < 0)
    {
        cerr << "Failed to initialize libsodium." << endl;
        return fail(setup);
    }

    string profile = "default";
    if (argc > 3)
    {
        profile = argv[3];
    }

    if (!isValidName(profile))
    {
        cerr << "Invalid profile name. Use 1-32 letters, digits, '-' or '_'." << endl;
        return fail(setup);
    }

    string profileDir;
    if (!prepareProfileDir(profile, profileDir))
    {
        cerr << "Failed to create profile folder: profiles/" << profile << endl;
        return fail(setup);
    }

    cout << "Profile: " << profile << endl;

    if (!loadOrCreateIdentity(profileDir + "/identity.key", setup.id))
    {
        cerr << "Failed to load identity." << endl;
        return fail(setup);
    }

    cout << "Your fingerprint: " << idFingerPrint(setup.id.pk) << endl;

    // Loading contacts
    setup.contactsPath = profileDir + '/' + CONTACTS_FILE;
    vector<string> contactsWarning;

    if (!loadContacts(setup.contactsPath, setup.contacts, contactsWarning))
    {
        cerr << "Failed to read contacts file: " << setup.contactsPath << endl;
        return fail(setup);
    }

    for (const string& warning : contactsWarning)
    {
        cerr << "contacts: " << warning << endl;
    }
    cout << "Loaded " << setup.contacts.size() << " contact(s)." << endl;

    // create client socket
    setup.sock = socket(AF_INET, SOCK_STREAM, 0);
    if (setup.sock < 0)
    {
		perror("Failed to create client socket");
		return fail(setup);
    }

    cout << "Client socket created" << endl;

    const char* serverIp = "127.0.0.1"; // default : this computer
    int portNum = 8080;                 // default : 8080
    if (argc > 1)
    {
        serverIp = argv[1];
    }

    if (argc > 2)
    {
        try
        {
            portNum = stoi(argv[2]);
        }
        catch (const exception& e)
        {
            cerr << "Invalid port: " << argv[2] << e.what() << endl;
            return fail(setup);
        }
        if (portNum < 1 || portNum > 65535)
        {
            cerr << "Port must be between 1 and 65535" << endl;
            return fail(setup);
        }
    }

    // define server address
    sockaddr_in serverAddr{};
    serverAddr.sin_family = AF_INET;
    serverAddr.sin_port = htons(portNum);

    if (inet_pton(AF_INET, serverIp, &serverAddr.sin_addr) <= 0)
    {
        cerr << "Invalid server address:" << serverIp << endl;
        return fail(setup);
    }

    // connect to server
    if (connect(setup.sock, (struct sockaddr*)&serverAddr, sizeof(serverAddr)) < 0)
    {
		cerr << "Failed to connect to server" << endl;
		return fail(setup);
    }

    if (!setNoDelay(setup.sock))
    {
        cerr << "Warning: could not set TCP_NODELAY" << endl;
    }

    cout << "Connected to server" << endl;

    MsgType type;
    string body;

    if (!receiveFrame(setup.sock, type, body) || type != MsgType::CHALLENGE || body.size() != CHALLENGE_BYTES)
    {
        cerr << "Login failed: unexpected reply from server." << endl;
        return fail(setup);
    }

    array<unsigned char, CHALLENGE_BYTES> challenge{};
    memcpy(challenge.data(), body.data(), challenge.size());
    
    // sign label and challenge
    unsigned char signature[crypto_sign_BYTES];
    if (!signLogin(setup.id, challenge, signature))
    {
        cerr << "Login failed: Could not sign challenge." << endl;
        return fail(setup);
    }

    vector<unsigned char> auth(setup.id.pk, setup.id.pk + crypto_sign_PUBLICKEYBYTES);
    auth.insert(auth.end(), signature, signature + crypto_sign_BYTES);

    if (!sendFrame(setup.sock, MsgType::AUTH, auth))
    {
        cerr << "Login failed: could not send AUTH." << endl;
        return fail(setup);
    }

    // wait for AUTH_OK (or the server's error message)
    if (!receiveFrame(setup.sock, type, body))
    {
        cerr << "Login failed: server closed the connection." << endl;
        return fail(setup);
    }
    if (type == MsgType::ERROR_MSG)
    {
        cerr << "Login failed: " << sanitizeForTerminal(body) << endl;
        return fail(setup);
    }
    if (type != MsgType::AUTH_OK)
    {
        cerr << "Login failed: unexpected reply from server." << endl;
        return fail(setup);
    }

    cout << "Logged in." << endl;

    cout << "Enter your chat name: ";
    getline(cin, setup.chatName);

    cout << endl;

    return true;
}

bool closeClient(ClientSetup& setup)
{
    sodium_memzero(setup.id.sk, sizeof(setup.id.sk));

    if (setup.sock < 0)
    {
        return true;
    }
    const int sock = setup.sock;
    setup.sock = -1;
    return close(sock) == 0;
}