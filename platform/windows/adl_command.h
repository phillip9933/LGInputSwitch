#pragma once
#include "../../core/input_switcher.h"
int SendAdlDdc2Test(int adapter, int display, const lg::InputCommand &command);
int SendAdlCommand(int adapter, int display, const lg::InputCommand &command);
