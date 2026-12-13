int RunAnsiSequenceParserTests();
int RunOscHyperlinkTests();
int RunTerminalCellModelTests();
int RunEncodedTextDecoderTests();
int RunGoogleSearchTests();

int main()
{
    const int failures = RunAnsiSequenceParserTests() | RunOscHyperlinkTests()
        | RunTerminalCellModelTests() | RunEncodedTextDecoderTests()
        | RunGoogleSearchTests();
    return failures ? 1 : 0;
}
