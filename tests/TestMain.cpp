#include "TestHelpers.h"
#include "state/PresetManager.h"

#include <iostream>

// 使い方:
//   polybrisk_tests                          すべてのテスト
//   polybrisk_tests --category <名前>...     指定したカテゴリだけ (サニタイザーで一部だけ回すとき)
//   polybrisk_tests --preset-worker ...      PresetGuardTests / SafeFileTests が起動する別プロセス側の処理
//
// 環境変数 POLYBRISK_TEST_TEMP_DIR: テストの一時フォルダーを作る場所 (既定はシステムの一時フォルダー)。
// ユーザーの実際のプリセットフォルダー (~/Library/Application Support/POLYBRISK) は、読みも書きもしない:
// プリセットの場所を省略したプロセッサーは、テスト用の空の一時フォルダーを使う。
#if JUCE_WINDOWS
namespace
{
/** Windows の JUCE は、ログをデバッガーへだけ送る (OutputDebugString)。テストの経過と失敗の内容が端末とログのファイルに
    残るように、macOS と同じく標準エラーへ出す。 */
struct StderrLogger final : juce::Logger
{
    void logMessage (const juce::String& message) override    { std::cerr << message.toRawUTF8() << std::endl; }
};
}
#endif

int main (int argc, char** argv)
{
    // APVTS が Timer / MessageManager を使うため GUI サブシステムを初期化する
    juce::ScopedJuceInitialiser_GUI juceInit;

   #if JUCE_WINDOWS
    StderrLogger stderrLogger;
    juce::Logger::setCurrentLogger (&stderrLogger);
    struct LoggerReset { ~LoggerReset() { juce::Logger::setCurrentLogger (nullptr); } } loggerReset;
   #endif

    juce::StringArray arguments;
    for (int i = 1; i < argc; ++i)
        arguments.add (juce::String::fromUTF8 (argv[i]));

    const polybrisk::test::TempFolder defaultRoot ("default_root");
    polybrisk::PresetManager::setDefaultRootForTests (defaultRoot.folder);

    if (arguments.size() > 0 && arguments[0] == "--preset-worker")
    {
        arguments.remove (0);
        return polybrisk::test::runPresetWorker (arguments);
    }

    juce::UnitTestRunner runner;
    runner.setAssertOnFailure (false);

    if (arguments.size() > 1 && arguments[0] == "--category")
    {
        // まとめて 1 回で実行する (カテゴリごとに実行すると、結果が最後のカテゴリの分だけになる)
        juce::Array<juce::UnitTest*> tests;

        for (int i = 1; i < arguments.size(); ++i)
            tests.addArray (juce::UnitTest::getTestsInCategory (arguments[i]));

        runner.runTests (tests);
    }
    else if (arguments.isEmpty())
    {
        runner.runAllTests();
    }
    else
    {
        std::cerr << "usage: polybrisk_tests [--category <name>...]" << std::endl;
        return 2;
    }

    int failures = 0;
    int passes = 0;

    for (int i = 0; i < runner.getNumResults(); ++i)
    {
        if (const auto* result = runner.getResult (i))
        {
            failures += result->failures;
            passes += result->passes;
        }
    }

    polybrisk::PresetManager::setDefaultRootForTests ({});
    std::cout << "\nPOLYBRISK tests: " << passes << " passed, " << failures << " failed" << std::endl;
    return failures == 0 && passes > 0 ? 0 : 1;
}
