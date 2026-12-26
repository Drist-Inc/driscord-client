#pragma once

#include "api/spaces/editor/editor.hpp"

namespace driscord::spaces {
    enum class DraftState
    {
        Inactive,
        Clean,
        Dirty,
        Stroking,
        Conflict
    };

    struct DraftSelection {
        int object = 0;
        int room = 0;
        int wall = 0;
        int outline = 0;
        int saving_room = 0;
        bool room_form_changed = false;
    };

    // On conflict the local scene, selection and undo stack stay intact.
    [[nodiscard]] DraftState rebase_draft(Editor& editor,
                                          Scene& draft,
                                          const SceneDocument& base,
                                          const SceneDocument& remote,
                                          DraftSelection& selection,
                                          Scene* saved = nullptr);
} // namespace driscord::spaces
