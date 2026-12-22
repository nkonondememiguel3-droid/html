/*
 * media_miniaudio.h - miniaudio with only the parts used here. Its options
 * change its structures, so they must be the same wherever it is included.
 */
#ifndef MEDIA_MINIAUDIO_H
#define MEDIA_MINIAUDIO_H

#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#include "miniaudio.h"

#endif /* MEDIA_MINIAUDIO_H */
