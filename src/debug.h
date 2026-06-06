#pragma once
#include "state.h"

StateSnapshot snapshot_get();
void snapshot_set(const StateSnapshot& s);
