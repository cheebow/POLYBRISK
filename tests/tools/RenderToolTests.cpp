#include "TestHelpers.h"

namespace
{
using polybrisk::test::TempFolder;
using polybrisk::test::folderFingerprint;

/** 開発ツール polybrisk_render を、別プロセスとして実行する (LEGACY-012)。
    作業ディレクトリーを指定するために、シェルを経由する。 */
struct ToolRun
{
    int exitCode = -1;
    juce::String output;
};

juce::String quoted (const juce::String& text)
{
    return "'" + text.replace ("'", "'\\''") + "'";
}

ToolRun runTool (const juce::File& workingDirectory, const juce::String& arguments)
{
    ToolRun run;
    juce::ChildProcess process;
   #if JUCE_WINDOWS
    // Windows: cmd.exe で同じことをする (フォルダーを移り、道具を実行し、標準エラーも一緒に読む)。/s は、/c の後の全体を囲む
    // 引用符だけを外す。パスは二重引用符で囲む (Windows のパスに二重引用符は入らない)
    const auto inQuotes = [] (const juce::String& text) { return "\"" + text + "\""; };
    const auto command = "cd /d " + inQuotes (workingDirectory.getFullPathName()) + " && "
                       + inQuotes (juce::File (POLYBRISK_RENDER_TOOL).getFullPathName()) + " " + arguments + " 2>&1";

    if (! process.start ("cmd.exe /d /s /c " + inQuotes (command)))
        return run;
   #else
    const auto command = "cd " + quoted (workingDirectory.getFullPathName()) + " && " + quoted (POLYBRISK_RENDER_TOOL) + " " + arguments + " 2>&1";

    if (! process.start (juce::StringArray { "/bin/sh", "-c", command }))
        return run;
   #endif

    run.output = process.readAllProcessOutput();
    process.waitForProcessToFinish (300000);
    run.exitCode = static_cast<int> (process.getExitCode());
    return run;
}

class RenderToolTests final : public juce::UnitTest
{
public:
    RenderToolTests() : juce::UnitTest ("Render tool", "tools") {}

    void runTest() override
    {
        if (! juce::File (POLYBRISK_RENDER_TOOL).existsAsFile())
        {
            beginTest ("polybrisk_render is built");
            expect (false, juce::String ("not found: ") + POLYBRISK_RENDER_TOOL);
            return;
        }

        beginTest ("Help, missing arguments and unknown options write nothing");
        {
            const TempFolder cwd;

            const auto help = runTool (cwd.folder, "--help");
            expectEquals (help.exitCode, 0);
            expect (help.output.contains ("usage:"));

            expectEquals (runTool (cwd.folder, "-h").exitCode, 0);
            expectEquals (runTool (cwd.folder, "").exitCode, 2);
            expectEquals (runTool (cwd.folder, "--screenshots").exitCode, 2);                  // 以前は、カレントディレクトリーへ書いた
            expectEquals (runTool (cwd.folder, "--screenshots --overwrite").exitCode, 2);
            expectEquals (runTool (cwd.folder, "--screenshots a b").exitCode, 2);
            expectEquals (runTool (cwd.folder, "--no-such-option").exitCode, 2);               // 以前は "--no-such-option" というフォルダーへ書き始めた
            expectEquals (runTool (cwd.folder, "--no-such-option out").exitCode, 2);
            expectEquals (runTool (cwd.folder, "-x").exitCode, 2);
            expectEquals (runTool (cwd.folder, "--levels out").exitCode, 2);
            expectEquals (runTool (cwd.folder, "out not-a-rate").exitCode, 2);
            expectEquals (runTool (cwd.folder, "out 48000abc").exitCode, 2);
            expectEquals (runTool (cwd.folder, "out 1e99999999999").exitCode, 2);
            expectEquals (runTool (cwd.folder, "out 48000 extra").exitCode, 2);
            expectEquals (runTool (cwd.folder, "--help --screenshots out").exitCode, 0);       // ヘルプが優先。何も書かない

            expectEquals (folderFingerprint (cwd.folder), juce::String());
            expectEquals (cwd.folder.getNumberOfChildFiles (juce::File::findFilesAndDirectories), 0);
        }

        beginTest ("Screenshots: written into a clean folder; existing images are never replaced unless --overwrite is given");
        {
            const TempFolder cwd;
            const auto out = cwd.folder.getChildFile ("shots");

            const auto first = runTool (cwd.folder, "--screenshots shots");
            expectEquals (first.exitCode, 0, first.output);
            const auto images = out.findChildFiles (juce::File::findFiles, false, "*.png");
            expect (images.size() >= 10, "images: " + juce::String (images.size()));

            for (const auto& image : images)
            {
                juce::MemoryBlock bytes;
                image.loadFileAsData (bytes);
                expect (bytes.getSize() > 1000 && static_cast<juce::uint8> (bytes[0]) == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' && bytes[3] == 'G', image.getFileName());
            }

            expectEquals (out.getNumberOfChildFiles (juce::File::findFiles), images.size());     // 一時ファイルが残っていない

            // 同じフォルダーへもう一度: 何も書かずに終わる
            const auto before = folderFingerprint (cwd.folder);
            const auto second = runTool (cwd.folder, "--screenshots shots");
            expectEquals (second.exitCode, 1);
            expect (second.output.contains ("already exists") && second.output.contains ("nothing was written"));
            expectEquals (folderFingerprint (cwd.folder), before);

            // 同じ名前の、関係のないファイルが 1 つだけある場合: それを残し、ほかの画像も書かない
            const auto mixed = cwd.folder.getChildFile ("mixed");
            mixed.createDirectory();
            mixed.getChildFile ("polybrisk_browser.png").replaceWithText ("an old picture that must survive");
            const auto mixedBefore = folderFingerprint (mixed);
            expectEquals (runTool (cwd.folder, "--screenshots mixed").exitCode, 1);
            expectEquals (folderFingerprint (mixed), mixedBefore);

            // 意図した上書き
            const auto third = runTool (cwd.folder, "--screenshots mixed --overwrite");
            expectEquals (third.exitCode, 0, third.output);
            expectEquals (mixed.findChildFiles (juce::File::findFiles, false, "*.png").size(), images.size());
            expect (mixed.getChildFile ("polybrisk_browser.png").getSize() > 1000);
            expectEquals (mixed.getNumberOfChildFiles (juce::File::findFiles), images.size());
        }

        beginTest ("WAV output: an existing file of the same name stops the run before anything is rendered or written");
        {
            const TempFolder cwd;
            const auto out = cwd.folder.getChildFile ("wav");
            out.createDirectory();
            out.getChildFile ("001_Anthem_Saw.wav").replaceWithText ("an old render that must survive");
            const auto before = folderFingerprint (cwd.folder);

            const auto run = runTool (cwd.folder, "wav 48000");
            expectEquals (run.exitCode, 1);
            expect (run.output.contains ("001_Anthem_Saw.wav") && run.output.contains ("nothing was written"));
            expectEquals (folderFingerprint (cwd.folder), before);
        }
    }
};

RenderToolTests renderToolTests;
} // namespace
