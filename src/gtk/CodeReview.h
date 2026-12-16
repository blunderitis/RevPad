#pragma once
#include <gtk/gtk.h>
#include "../Review/Session.h"

using OpenReviewLocation = void (*)(GtkApplication*, GFile*, int line);
void showCodeReview(GtkWindow* parent, GFile* folder, GFile* active, bool build, OpenReviewLocation open,
                    bool tests = false, const Review::Session& session = {}, const std::string& testName = {});
