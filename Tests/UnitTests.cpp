int RunAnsiSequenceParserTests();
int RunOscHyperlinkTests();
int RunTerminalCellModelTests();
int RunEncodedTextDecoderTests();
int RunImagePreviewTests();
int RunGoogleSearchTests();
int RunSshHelpersTests();

int main()
{
    const int failures = RunAnsiSequenceParserTests() | RunOscHyperlinkTests()
        | RunTerminalCellModelTests() | RunEncodedTextDecoderTests()
        | RunImagePreviewTests() | RunGoogleSearchTests()
        | RunSshHelpersTests();
    return failures ? 1 : 0;
}
