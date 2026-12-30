# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Matched 12 GiB K70U span profiles. All upper limits are exclusive."""
from typing import NamedTuple


class Span(NamedTuple):
    fd: str
    floor: int
    limit: int
    protocol: str | None = None


PROFILES = {
    2560: Span("e759131", 0x16c000000, 0x220000000),
    2816: Span("ae66897", 0x16c000000, 0x220000000),
    4160: Span("13bc5be", 0x16c000000, 0x274000000, "373bb462"),
    6208: Span("aa80428", 0x16c000000, 0x2f4000000, "373bb461"),
    7744: Span("23052cf", 0x144000000, 0x32a000000, "373bb463"),
}
