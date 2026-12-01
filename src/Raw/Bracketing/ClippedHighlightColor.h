#pragma once
#include "ProcessingInternal.h"

namespace Raw::Bracketing::Highlight {
enum class ClippingEvidence { EntireBracket, ReferenceOnly };
bool MarkBracketClipping(const std::vector<std::size_t>& activeGroups,std::vector<std::vector<Observation>>&,
    std::size_t owner,std::size_t first,unsigned width);
bool CompleteHighlights(const ProcessingRequest&,const PreparedDataset&,const Mfd::PreparedRawTile&,
    std::vector<std::vector<Observation>>&,std::size_t boundarySource,ClippingEvidence,
    const std::vector<std::size_t>& activeGroups,
    const std::array<double,4>& neutral,
    const std::vector<std::size_t>& cells,std::string& error);
}
