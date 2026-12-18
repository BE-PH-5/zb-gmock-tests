// fake Wire.h
// Mcp23017::Config stores a TwoWire*, but nothing ever calls it in these tests
// because the Mcp23017 functions get replaced (see tests/test_sonar_mcp.cpp)
#pragma once
class TwoWire {};
extern TwoWire Wire;
