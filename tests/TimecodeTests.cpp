// The toolbar's time field (TimecodeParse.h): written and read as iZotope RX
// writes a time, hh:mm:ss.mmm, so one pastes into the other.
#include "TestAssert.h"

#include "../Source/Utils/TimecodeParse.h"

#include <cmath>
#include <cstdio>

namespace
{
bool reads(const char *text, double seconds)
{
  const auto value = timecode::parse(text);
  return value.has_value() && std::abs(*value - seconds) < 1.0e-9;
}

void writtenAsRxWritesIt()
{
  CHECK(timecode::format(0.0) == "00:00:00.000");
  CHECK(timecode::format(16.418) == "00:00:16.418");
  CHECK(timecode::format(180.377) == "00:03:00.377");
  CHECK(timecode::format(3725.0496) == "01:02:05.050"); // rounded, with hours
  CHECK(timecode::format(59.9996) == "00:01:00.000");   // the carry
  CHECK(timecode::format(-1.0) == "00:00:00.000");
}

void readsWhatRxWrites()
{
  CHECK(reads("00:03:00.377", 180.377));
  CHECK(reads(" 00:00:16.418 ", 16.418));
  CHECK(reads("01:02:05.05", 3725.05));
  CHECK(reads("00:03:00", 180.0)); // three parts: hours, minutes, seconds
  CHECK(reads("03:00.377", 180.377));
  CHECK(reads("62.345", 62.345));
  CHECK(reads("62", 62.0));
  CHECK(!timecode::parse("").has_value());
  CHECK(!timecode::parse("1:2:3:4").has_value());
  CHECK(!timecode::parse("00:0a:01.000").has_value());
  CHECK(!timecode::parse("-5").has_value());
}

// What the field shows goes back in as the same time.
void whatIsShownReadsBack()
{
  for (const double seconds : {0.0, 0.001, 35.242, 59.999, 60.0, 193.774, 3599.999, 7384.5})
    CHECK(reads(timecode::format(seconds).c_str(), seconds));
}
} // namespace

int main()
{
  writtenAsRxWritesIt();
  readsWhatRxWrites();
  whatIsShownReadsBack();
  std::printf("TimecodeTests passed\n");
  return 0;
}
