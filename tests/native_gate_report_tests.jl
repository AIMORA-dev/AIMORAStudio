# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
using Test
include(joinpath(@__DIR__, "..", "tools", "qualify-native-gate.jl"))

@testset "Native gate successful row identity" begin
    xml = """
    <TestCase>
      <TestFunction name="initTestCase"><Incident type="pass" file="" line="0" /></TestFunction>
      <TestFunction name="edit">
        <Message type="qwarn"><DataTag><![CDATA[endpoint]]></DataTag></Message>
        <Message type="qwarn"><DataTag><![CDATA[endpoint]]></DataTag></Message>
        <Incident type="pass" file="" line="0"><DataTag><![CDATA[endpoint]]></DataTag></Incident>
      </TestFunction>
      <TestFunction name="reopen">
        <Incident type="pass" file="" line="0"><DataTag><![CDATA[endpoint]]></DataTag></Incident>
      </TestFunction>
      <TestFunction name="cleanupTestCase"><Incident type="pass" file="" line="0" /></TestFunction>
    </TestCase>
    """
    cases = gate_report_cases(xml)
    @test cases.functions == ["initTestCase", "edit", "reopen", "cleanupTestCase"]
    @test cases.incidents == 4
    @test length(cases.row_records) == 2
    @test cases.row_records[1] == Dict("function" => "edit", "row" => "endpoint")
    @test cases.row_records[2] == Dict("function" => "reopen", "row" => "endpoint")
    @test_throws ErrorException gate_report_cases("""
        <TestFunction name="edit"><Message type="qwarn"><DataTag><![CDATA[endpoint]]></DataTag></Message></TestFunction>
        """)
    @test_throws ErrorException gate_report_cases("""
        <TestFunction name="edit"><Incident type="pass"/><Incident type="pass"><DataTag><![CDATA[a]]></DataTag></Incident><Incident type="pass"><DataTag><![CDATA[a]]></DataTag></Incident></TestFunction>
        """)
    @test_throws ErrorException gate_report_cases("""
        <TestFunction name="edit"><Incident type="pass"/></TestFunction><TestFunction name="edit"><Incident type="pass"/></TestFunction>
        """)
end
println("NATIVE_GATE_REPORT_ROW_IDENTITY_VERIFIED")
