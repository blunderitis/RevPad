#pragma once

#include <gio/gio.h>
#include <memory>
#include "../Review/Session.h"

namespace Scintilla { class ScintillaCall; }

class GitChanges
{
public:
    explicit GitChanges(Scintilla::ScintillaCall& editor);
    ~GitChanges();
    void setVisible(bool visible);
    void setSession(const Review::Session& session);
    void blame(int line);
    void cancelBlame();
    bool revert(int line);
    void setFile(GFile* file);
    void refresh(bool reloadBaseline);
    void pollBaseline();
    void navigate(bool previous);
    void showDeletion(int line);
    void dismissDeletion();
    void dismissMovedDeletion();

private:
    struct State;
    std::shared_ptr<State> state;
};
