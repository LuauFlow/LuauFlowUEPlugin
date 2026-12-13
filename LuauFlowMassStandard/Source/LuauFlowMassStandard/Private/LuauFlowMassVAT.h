// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "CoreTypes.h"

struct FMassISMCSharedData;

namespace LuauFlow::MassVAT
{
// Before writing any custom floats, align stationary adds with the IDs Mass will
// actually insert and return the number of floats the component can receive.
int32 PrepareStationaryAdds(FMassISMCSharedData& Shared, int32 RequestedWidth);
}
