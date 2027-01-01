#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "engine/platform/Languages.hpp"
#include "engine/platform/PlatformHost.hpp"

// The player's preferred languages (issue #654; docs/platform.html#languages)
using namespace N2Engine::Platform;
using Tags = std::vector<std::string>;

TEST(LanguagesTest, AListIsTidied)
{
    EXPECT_EQ(TidyLanguages(Tags{"zh-Hant-TW", "en_US", "ja"}), (Tags{"zh-Hant-TW", "en-US", "ja"}));
    EXPECT_EQ(TidyLanguages(Tags{"en-US-u-hc-h12", "en-US", "de-x-private"}), (Tags{"en-US", "de"})) << "extensions, repeats";
    EXPECT_EQ(TidyLanguages(Tags{"ca-ES-valencia", "es-419"}), (Tags{"ca-ES-valencia", "es-419"}));
    EXPECT_EQ(TidyLanguages(Tags{"", "und", "C", "POSIX", "x-own", "12", "en--US", "en-", "a b", "*", "averylongword"}), Tags{});
}

TEST(LanguagesTest, TheEnvironmentNamesTheLocaleAndAList)
{
    EXPECT_EQ(LanguagesFromEnvironment(nullptr, nullptr, nullptr, "zh_TW.UTF-8"), Tags{"zh-TW"});
    EXPECT_EQ(LanguagesFromEnvironment(nullptr, "ja_JP.UTF-8", "de_DE", "en_US"), Tags{"ja-JP"});
    EXPECT_EQ(LanguagesFromEnvironment(nullptr, "", "de_DE", "en_US"), Tags{"de-DE"}) << "an empty variable is not set";
    EXPECT_EQ(LanguagesFromEnvironment("pt_BR:pt:en", nullptr, nullptr, "pt_BR.UTF-8"), (Tags{"pt-BR", "pt", "en"}));
    EXPECT_EQ(LanguagesFromEnvironment(":fr::", nullptr, nullptr, "en_GB"), (Tags{"fr", "en-GB"}));
}

TEST(LanguagesTest, TheCLocaleNamesNoLanguage)
{
    EXPECT_EQ(LanguagesFromEnvironment(nullptr, nullptr, nullptr, nullptr), Tags{});
    EXPECT_EQ(LanguagesFromEnvironment(nullptr, nullptr, nullptr, "C.UTF-8"), Tags{});
    EXPECT_EQ(LanguagesFromEnvironment("fr", "C", nullptr, "fr_FR"), Tags{}) << "LANGUAGE counts only with another locale";
    EXPECT_EQ(LanguagesFromEnvironment("fr", "POSIX", nullptr, nullptr), Tags{});
}

TEST(LanguagesTest, AModifierCanNameTheScriptOrTheVariant)
{
    EXPECT_EQ(LanguagesFromEnvironment(nullptr, nullptr, nullptr, "sr_RS.UTF-8@latin"), Tags{"sr-Latn-RS"});
    EXPECT_EQ(LanguagesFromEnvironment("sr@latin", nullptr, nullptr, "de_DE@euro"), (Tags{"sr-Latn", "de-DE"}));
    EXPECT_EQ(LanguagesFromEnvironment(nullptr, nullptr, nullptr, "ca_ES@valencia"), Tags{"ca-ES-valencia"});
}

TEST(LanguagesTest, TheSystemsAreCleanTags)
{
    const Tags system = SystemLanguages();
    EXPECT_EQ(TidyLanguages(system), system);
#if defined(_WIN32) || defined(__APPLE__)
    EXPECT_FALSE(system.empty());
#endif
    EXPECT_EQ(MakeHeadlessHost()->PreferredLanguages(), system) << "a host that is told nothing else";
}
