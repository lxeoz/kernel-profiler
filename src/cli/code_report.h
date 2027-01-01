#pragma once
#include "analysis/annotated_code.h"
#include "base/error.h"

namespace kprof::cli
{
// sources: parallel to FunctionCode::files. rows: lines in the summary. Unless `whole`, the
// stretches without samples are left out.
void printCode(const AnnotatedCode& code, std::span<const Result<SourceText>> sources, size_t rows, bool whole);
// The other functions that match what the user typed; the first one has already been printed.
void printOtherMatches(std::span<const std::string> matches);
}
