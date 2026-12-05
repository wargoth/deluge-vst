#pragma once
#include "gui/ui/root_ui.h"
class UI : public RootUI {};
inline UI* getCurrentUI() { return nullptr; }
