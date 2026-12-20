#pragma once

#include "net/Ping.hpp"

#include <cstdint>

// The connection to the server, timed from the RakNet datagrams the game sends and receives anyway. Facet sends
// nothing to the server, holds no datagram back and changes none. The game's own calls to sendto, recvfrom,
// WSASendTo and WSARecvFrom are pointed at small stubs: in the game's import table when it calls them from there
// (no thread freeze), else through hooks on ws2_32. A stub calls the real function and then Facet. The stubs stay
// allocated after an unload, so a thread that sits in a blocking recvfrom meanwhile returns into the stub, which then
// only passes the result on.
namespace net {

// starts reading the first time Ping turns on; false when none of the game's socket calls could be reached
bool start();
// the game's calls go straight to Windows again
void stop();
bool watching();
// "import table", "hooks" or "" while off; for the page
const char* route();

// any thread; the newest numbers, worked out at most once a frame by whichever thread asks first
ping::Stats stats();
// the round trip the Ping display shows in ms, -1 while the game has no RakNet server (a local world, the menus)
int ping();
// whether ping() is the live round trip or the server's own connected ping; set by the Ping display
void preferServer(bool on);
// the shortest live round trip of every eighth of a second, newest last, below 0 where there was none
void history(float (&out)[ping::historySize]);

// the microsecond clock the tracker runs on
uint64_t micros();

}
