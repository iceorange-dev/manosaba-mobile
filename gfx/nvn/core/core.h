// Shared by the replay and the backends
#pragma once
#include "../../../host/dm.h"
#include <stdatomic.h>
#include <stdbool.h>

#define RED_ONCE(...) do { static atomic_bool said_; if (!atomic_exchange(&said_, true)) LOG("[red] [nvn] " __VA_ARGS__); } while (0)
