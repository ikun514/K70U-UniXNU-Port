// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
// Diagnostic or owner-verified trust mode. Never authorize without ROTHKO_OWNER_TRUST.
#if defined(XNU_OWNER_ROOT_TRUST) && XNU_OWNER_ROOT_TRUST && !defined(ROTHKO_OWNER_TRUST)
#error "Rothko audit must not authorize a boot"
#endif
struct RothkoAuditEvidence {
    bool verified, readCompleted, unique, readOnly;
    uint32_t bsdMajor, bsdMinor;
};
extern "C" int rothkoMountedReadOnly(dev_t);
static RothkoAuditEvidence rothkoOsEvidence();

extern "C" int native_verified_block_root_authorized(dev_t mounted)
{
    if (mounted == (dev_t)-1 || !mounted || !rothkoMountedReadOnly(mounted)) return 0;
    const auto os = rothkoOsEvidence();
    if (!os.verified || !os.readCompleted || !os.unique || !os.readOnly ||
        os.bsdMajor > 255 || os.bsdMinor > 0xffffff) return 0;
    const uint32_t device = (os.bsdMajor << 24) | os.bsdMinor;
    return device == static_cast<uint32_t>(mounted);
}
