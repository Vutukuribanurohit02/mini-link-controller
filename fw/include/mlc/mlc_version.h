/**
 * @file mlc_version.h
 * @brief Semantic version of the public Mini Link Controller API.
 *
 * MAJOR: incompatible API/ABI change. MINOR: backward-compatible additions. PATCH: fixes.
 * Applications pass MLC_API_VERSION to mlc_init() so the library can reject a mismatched header.
 */
#ifndef MLC_VERSION_H
#define MLC_VERSION_H

#define MLC_API_VERSION_MAJOR (0U)
#define MLC_API_VERSION_MINOR (1U)
#define MLC_API_VERSION_PATCH (0U)

#define MLC_API_VERSION \
    ((MLC_API_VERSION_MAJOR << 16U) | (MLC_API_VERSION_MINOR << 8U) | MLC_API_VERSION_PATCH)

#endif /* MLC_VERSION_H */
