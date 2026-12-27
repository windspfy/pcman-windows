int RunAnsiSequenceParserTests();
int RunOscHyperlinkTests();
int RunTerminalCellModelTests();
int RunEncodedTextDecoderTests();
int RunImagePreviewTests();
int RunGoogleSearchTests();

int main()
{
    const int failures = RunAnsiSequenceParserTests() | RunOscHyperlinkTests()
        | RunTerminalCellModelTests() | RunEncodedTextDecoderTests()
        | RunImagePreviewTests() | RunGoogleSearchTests();
    return failures ? 1 : 0;
}
