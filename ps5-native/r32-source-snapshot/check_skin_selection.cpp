#include "source/SkinSelection.h"
using namespace skin_selection;
static_assert(advance(12,false,true,13).random);
static_assert(advance(12,true,true,13).skin == 0 && !advance(12,true,true,13).random);
static_assert(advance(11,false,false,13).skin == 12);
static_assert(advance(12,false,false,13).skin == 0);
static_assert(resolve(4,true,true,12,13) == 12 && resolve(4,false,true,12,13) == 4);
