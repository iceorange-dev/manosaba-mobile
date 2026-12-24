// NVN's takeover: the interface the game gets from nvnBootstrapLoader. Objects (device, pools, textures, samplers, windows, syncs) are real; state,
// bindings, draws and clears are recorded into the command memory the game gave and replayed at submit by the backend (nvn_backend.h: Metal, Vulkan).
// GPU address = CPU address; a sync object is a submission's fence value.
#include "../../host/hle.h"
#include "nvn.h"
#include "nvn_tex.h"
#include "../tex/nvn_fmt_mtl.h"
#include "../tex/nvn_deswizzle.h"
#include "nvn_backend.h"
#include "nvn_pace.h"
#include "../../host/front.h"
#include "../../host/game.h"
#include "nvn_perfline.h"
#include "../../host/plat.h"
#include <mach/mach_time.h>
#include <TargetConditionals.h>
#include <unistd.h>
#include <stdatomic.h>
#include <stdbool.h>

#include "hle/slots.inc"
#include "hle/device.inc"
#include "hle/pools.inc"
#include "hle/textures.inc"
#include "hle/samplers.inc"
#include "hle/programs.inc"
#include "hle/sync.inc"
#include "hle/queue.inc"
#include "hle/cmdbuf.inc"
#include "hle/render_cmds.inc"
#include "hle/state_objs.inc"
#include "hle/nops.inc"
#include "hle/present.inc"
