#pragma once

#include <kgraph/catalog.h>

namespace kgraph
{
    /** Gives a type, and each of its inputs and outputs, its words where it has none yet. */
    void Describe(NodeType& type);
}
