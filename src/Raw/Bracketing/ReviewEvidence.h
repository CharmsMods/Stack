#pragma once
#include "ProcessingInternal.h"

namespace Raw::Bracketing {
bool PrepareBurstReview(const ProcessingRequest&, PreparedDataset&, std::string&);
void FinishBurstReview(const ProcessingRequest&, BracketingResult&, const PreparedDataset&);
void ReadReviewSuggestions(BurstReview&,const std::string& set);
bool RememberReviewExamples(const BracketingRecipe&,const std::string& set);
struct ReviewWeights {
    unsigned width=0,height=0;
    bool authored=false;
    std::vector<std::array<float,4>> cells; // Speckles, detail protection, shadow rendering, measured flatness.
    std::array<float,4> At(float x,float y)const;
};
}
