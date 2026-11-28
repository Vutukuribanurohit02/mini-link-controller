"""Mirror of fw/include/mlc/mlc_status.h. Keep the values identical (append only)."""
from enum import IntEnum


class Status(IntEnum):
    OK = 0
    E_NULL = -1
    E_ARG = -2
    E_NOSPACE = -3
    E_FRAME_ABORT = -4
    E_FRAME_TOOLONG = -5
    E_CRC = -6
    E_TIMEOUT = -7
    E_STATE = -8
    E_VERSION = -9
