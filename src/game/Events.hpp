#pragma once

#include "Game.hpp"

// Entity events the server sends about other players, as the game hands them to the player object: a totem pop, a
// death. Read where the game reads them; nothing is sent or changed.
namespace events {

// ActorEvent ids
enum : int { Death = 3, InstantDeath = 61, Totem = 65 };

// the signature is there, so start() can hook it
bool found();
// hooks Player::handleEntityEvent the first time a module asks; false when it could not be made
bool start();
bool hooked();

// up to four listeners, each called on the game thread for every event of another player object; they must return
// at once
void onPlayer(void (*listener)(const game::Ref& who, int event));

// the local player struck this player within the last `ms` milliseconds, or an end crystal within blast reach of
// where the player is now in the last few seconds of them; game thread only, from start() on
bool fought(const game::Ref& who, unsigned ms);

}
