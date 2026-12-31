// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "OverCommand.h"

namespace RothkoCsf {
// IOExternalMethodArguments carries inline and descriptor forms. Accept
// only the exact, synchronous IOConnectCallStructMethod shapes in OverWire.
// The service must bind a distinct command to each authorized connection.
template<class Arguments>
bool overExternal(OverCommand &command, unsigned selector, Arguments &args,
                  unsigned version) {
    unsigned capacity=args.structureOutputSize;
    args.structureOutputSize=0;
    const bool scalar=args.scalarInputCount || args.scalarOutputCount;
    const bool descriptor=args.structureInputDescriptor || args.structureOutputDescriptor ||
                          args.structureOutputDescriptorSize || args.structureVariableOutputData;
    args.scalarOutputCount=0;
    args.structureOutputDescriptorSize=0;
    if (args.version!=version || args.selector!=selector || scalar || descriptor ||
        args.asyncWakePort || args.asyncReference || args.asyncReferenceCount) return false;
    if (!command.method(selector,args.structureInput,args.structureInputSize,
                        args.structureOutput,capacity)) return false;
    args.structureOutputSize=capacity;
    return true;
}
}
