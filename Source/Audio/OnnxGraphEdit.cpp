#include "OnnxGraphEdit.h"

#include <vector>

namespace onnxedit
{
namespace
{
using Bytes = std::vector<unsigned char>;

struct Field
{
  int number = 0;
  int wire = 0;
  size_t start = 0;      // the field's key
  size_t valueStart = 0; // its value (after the length, for wire type 2)
  size_t end = 0;        // after it
};

bool varint(const Bytes &b, size_t &i, size_t end, unsigned long long &out)
{
  out = 0;
  for (int shift = 0; i < end && shift < 64; shift += 7)
  {
    const auto c = b[i++];
    out |= static_cast<unsigned long long>(c & 0x7f) << shift;
    if ((c & 0x80) == 0)
      return true;
  }
  return false;
}

/** The fields of the message in [from, to); false if they do not read. */
bool fields(const Bytes &b, size_t from, size_t to, std::vector<Field> &out)
{
  size_t i = from;
  while (i < to)
  {
    Field f;
    f.start = i;
    unsigned long long key = 0;
    if (!varint(b, i, to, key))
      return false;
    f.number = static_cast<int>(key >> 3);
    f.wire = static_cast<int>(key & 7);
    unsigned long long value = 0;
    switch (f.wire)
    {
    case 0:
      if (!varint(b, i, to, value))
        return false;
      f.valueStart = f.start;
      break;
    case 1:
      i += 8;
      break;
    case 5:
      i += 4;
      break;
    case 2:
      if (!varint(b, i, to, value) || value > to - i)
        return false;
      f.valueStart = i;
      i += static_cast<size_t>(value);
      break;
    default:
      return false;
    }
    if (i > to)
      return false;
    f.end = i;
    out.push_back(f);
  }
  return true;
}

void putVarint(Bytes &out, unsigned long long v)
{
  while (v >= 0x80)
  {
    out.push_back(static_cast<unsigned char>(v | 0x80));
    v >>= 7;
  }
  out.push_back(static_cast<unsigned char>(v));
}

void putBytes(Bytes &out, int number, const Bytes &value)
{
  putVarint(out, static_cast<unsigned long long>(number) << 3 | 2);
  putVarint(out, value.size());
  out.insert(out.end(), value.begin(), value.end());
}

void putString(Bytes &out, int number, const std::string &value)
{
  putBytes(out, number, Bytes(value.begin(), value.end()));
}

std::string text(const Bytes &b, const Field &f) { return std::string(b.begin() + static_cast<long>(f.valueStart), b.begin() + static_cast<long>(f.end)); }

/** ValueInfoProto: `name`, a float tensor of shape [1, T]. */
Bytes floatInput(const std::string &name)
{
  Bytes one, t, shape, tensor, type, info;
  putVarint(one, 1 << 3 | 0); // dim_value
  putVarint(one, 1);
  putString(t, 2, "T"); // dim_param
  putBytes(shape, 1, one);
  putBytes(shape, 1, t);
  putVarint(tensor, 1 << 3 | 0); // elem_type FLOAT
  putVarint(tensor, 1);
  putBytes(tensor, 2, shape);
  putBytes(type, 1, tensor); // tensor_type
  putString(info, 1, name);
  putBytes(info, 2, type);
  return info;
}
} // namespace

std::optional<juce::MemoryBlock> outputAsInput(const juce::MemoryBlock &model, const std::string &opType,
                                               std::string &inputName)
{
  const auto *data = static_cast<const unsigned char *>(model.getData());
  Bytes b(data, data + model.getSize());
  std::vector<Field> top;
  if (!fields(b, 0, b.size(), top))
    return std::nullopt;
  const Field *graph = nullptr;
  for (const auto &f : top)
    if (f.number == 7 && f.wire == 2) // ModelProto.graph
      graph = &f;
  if (graph == nullptr)
    return std::nullopt;
  std::vector<Field> inGraph;
  if (!fields(b, graph->valueStart, graph->end, inGraph))
    return std::nullopt;

  // The one node of that kind, and its output's place in the bytes.
  Field output;
  int found = 0;
  for (const auto &f : inGraph)
  {
    if (f.number != 1 || f.wire != 2) // GraphProto.node
      continue;
    std::vector<Field> node;
    if (!fields(b, f.valueStart, f.end, node))
      return std::nullopt;
    bool ofKind = false;
    Field out;
    int outputs = 0;
    for (const auto &n : node)
    {
      if (n.number == 4 && n.wire == 2 && text(b, n) == opType) // op_type
        ofKind = true;
      if (n.number == 2 && n.wire == 2) // output
      {
        ++outputs;
        out = n;
      }
    }
    if (!ofKind)
      continue;
    if (++found > 1 || outputs != 1 || out.end == out.valueStart)
      return std::nullopt;
    output = out;
  }
  if (found != 1)
    return std::nullopt;

  inputName = text(b, output);
  // The node's output renamed, to the same length: nothing else moves.
  auto &last = b[output.end - 1];
  last = last == '_' ? '-' : '_';

  // The graph with the new input after the rest; the model around it.
  Bytes newGraph(b.begin() + static_cast<long>(graph->valueStart), b.begin() + static_cast<long>(graph->end));
  putBytes(newGraph, 11, floatInput(inputName)); // GraphProto.input
  Bytes edited(b.begin(), b.begin() + static_cast<long>(graph->start));
  putBytes(edited, 7, newGraph);
  edited.insert(edited.end(), b.begin() + static_cast<long>(graph->end), b.end());
  return juce::MemoryBlock(edited.data(), edited.size());
}
} // namespace onnxedit
