#pragma once
// Fake: only the name a hub port uses for its product string. The real Profile's out of line virtuals
// would need profile.cpp and everything it pulls in.
class Profile
{
public:
    char name[32] = {};
};
