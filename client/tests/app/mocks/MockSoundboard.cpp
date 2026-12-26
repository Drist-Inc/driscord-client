#include "MockSoundboard.h"

bool MockSoundboard::userMuted(int userId) const { return mutedUsers_.contains(userId); }

void MockSoundboard::setUserMuted(int userId, bool muted) {
    if (userId <= 0 || userMuted(userId) == muted)
        return;

    if (muted)
        mutedUsers_.insert(userId);
    else
        mutedUsers_.remove(userId);

    emit changed();
    emit userMutesChanged();
}
