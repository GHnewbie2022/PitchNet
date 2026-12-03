// "System default" language (Utils/Localization.h): the language the user
// set for the system, the same in the App and in a plug-in's host.
//
// 2026-12-03: in Cubase the plug-in's System default read English while the
// App read Traditional Chinese. The detection read the process's locale, and
// macOS gives a process the language of its own bundle's localizations -
// Cubase has English, zh_CN and 7 more but no zh-Hant, so its locale is
// en_TW. It reads the user's preferred languages now.
#include "../Source/Utils/Localization.h"
#include "TestAssert.h"

#include <cstdio>
#include <cstring>

namespace
{
void theTags()
{
    const auto code = [](const char *tag, const char *region = "")
    { return Localization::codeForLanguage(tag, region); };
    // macOS's preferred-language tags.
    CHECK(code("zh-Hant-TW", "TW") == "zh-TW");
    CHECK(code("zh-Hant-HK") == "zh-TW");
    CHECK(code("zh-Hans-CN", "CN") == "zh");
    CHECK(code("zh-Hans-TW", "TW") == "zh"); // the script decides
    // Without a script: the region.
    CHECK(code("zh-TW") == "zh-TW");
    CHECK(code("zh", "HK") == "zh-TW");
    CHECK(code("zh", "CN") == "zh");
    CHECK(code("ja-JP") == "ja" && code("ko-KR") == "ko" && code("es-419") == "es");
    CHECK(code("pt-BR") == "pt" && code("ru-RU") == "ru");
    CHECK(code("en-TW", "TW") == "en" && code("fr-FR") == "en");
}

#if JUCE_MAC
// The detection run as this program, and as the same program inside an
// application bundle shaped like Cubase's (English and Simplified Chinese
// only). The two agree: the host's localizations do not decide it. On a
// system set to a language that bundle lacks, the old reading of the
// process locale said English inside it.
void theHostDoesNotDecide()
{
    const auto self = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getNonexistentChildFile("LanguageTests-host", "");
    const auto contents = dir.getChildFile("Host.app").getChildFile("Contents");
    const auto inside = contents.getChildFile("MacOS").getChildFile("LanguageTests");
    CHECK(contents.getChildFile("MacOS").createDirectory());
    for (const auto *lproj : {"English.lproj", "zh_CN.lproj"})
        CHECK(contents.getChildFile("Resources").getChildFile(lproj).createDirectory());
    CHECK(contents.getChildFile("Info.plist").replaceWithText(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
        "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        "<plist version=\"1.0\"><dict>"
        "<key>CFBundleExecutable</key><string>LanguageTests</string>"
        "<key>CFBundleIdentifier</key><string>local.pitchnet.languagetests.host</string>"
        "<key>CFBundlePackageType</key><string>APPL</string>"
        "<key>CFBundleDevelopmentRegion</key><string>English</string>"
        "</dict></plist>\n"));
    CHECK(self.copyFileTo(inside));
    CHECK(inside.setExecutePermission(true));

    juce::ChildProcess child;
    CHECK(child.start(juce::StringArray{inside.getFullPathName(), "--detected"}));
    const auto there = child.readAllProcessOutput().trim();
    const auto here = Localization::detectSystemLanguageCode();
    std::printf("  system default: %s here, %s inside a Cubase-like bundle\n",
                here.toRawUTF8(), there.toRawUTF8());
    CHECK(here.isNotEmpty() && there == here);
    dir.deleteRecursively();
}
#endif
} // namespace

int main(int argc, char *argv[])
{
    if (argc > 1 && std::strcmp(argv[1], "--detected") == 0)
    {
        std::printf("%s\n", Localization::detectSystemLanguageCode().toRawUTF8());
        return 0;
    }
    juce::ScopedJuceInitialiser_GUI juce;
    theTags();
   #if JUCE_MAC
    theHostDoesNotDecide();
   #endif
    std::printf("LanguageTests: all passed\n");
    return 0;
}
