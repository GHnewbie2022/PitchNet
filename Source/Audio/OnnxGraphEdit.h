#pragma once

#include "../JuceHeader.h"

#include <optional>
#include <string>

/**
 * Small edits to an ONNX model's bytes before a session is made from them
 * (the file on disk is left as it is). Only the protobuf wire format is
 * read: no ONNX library.
 *
 * GAME's segmenter draws its own noise (one RandomUniformLike, seeded by
 * the runtime from the clock), so the same recording split into notes
 * differently on every analysis (the user, 2026-11-29: fix it). Its noise
 * is made an input instead, for the caller to give from a seed of its own
 * (GAMEDetector).
 */
namespace onnxedit
{
/** `model` with the output of its one node of `opType` taken from a new
 *  graph input of the same name (float, shape [1, T]); the node itself is
 *  left, its output renamed (to the same length) and unused. Nothing when
 *  the model is not one this can read, or has no such node or more than
 *  one. */
std::optional<juce::MemoryBlock> outputAsInput(const juce::MemoryBlock &model, const std::string &opType,
                                               std::string &inputName);
} // namespace onnxedit
