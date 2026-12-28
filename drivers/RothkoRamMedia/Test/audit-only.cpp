// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <stdint.h>
#include <assert.h>
using dev_t = int32_t;
#include "../AuditOnly.h"

static dev_t selected = 0x1000006;
static bool readOnly = true;
static RothkoAuditEvidence fixture = {true, true, true, true, 1, 6};
extern "C" int rothkoMountedReadOnly(dev_t device) { return readOnly && device == selected; }
static RothkoAuditEvidence rothkoOsEvidence() { return fixture; }
int main() {
    auto audit = native_verified_block_root_authorized;
    assert(audit(selected) && !audit(-1) && !audit(0) && !audit(selected+1));
    readOnly = false;
    assert(!audit(selected));
    readOnly = true;
    bool *conditions[] = {&fixture.verified, &fixture.readCompleted, &fixture.unique, &fixture.readOnly};
    for (auto bit : conditions) {
        *bit = false;
        assert(!audit(selected));
        *bit = true;
    }
    fixture.bsdMinor = 7;
    assert(!audit(selected));
    fixture.bsdMinor = 0x1000006;
    assert(!audit(selected));
    fixture.bsdMinor = 6;
    fixture.bsdMajor = 257;
    assert(!audit(selected));
    fixture.bsdMajor = 2;
    selected = 0x2000006;
    assert(audit(selected));
}
