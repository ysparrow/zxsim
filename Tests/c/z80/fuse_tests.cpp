// Port of Tests/Z80Tests/FuseTests.swift: FUSE core test vectors incl. per-cycle bus events.
#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <sstream>
#include "../test_util.h"
#include "test_machine.h"

namespace {

struct TestCase {
  std::string name;
  uint16_t regs[13];  // af bc de hl af' bc' de' hl' ix iy sp pc wz
  uint8_t i, r, iff1, iff2, im, halted;
  uint32_t endT;
  std::vector<std::pair<int, std::vector<uint8_t>>> mem;
};

std::vector<std::string> split_lines(const std::string& text) {
  std::vector<std::string> lines;
  size_t start = 0;
  while (true) {
    size_t p = text.find('\n', start);
    std::string l = text.substr(start, p == std::string::npos ? std::string::npos : p - start);
    if (!l.empty() && l.back() == '\r') l.pop_back();   // tolerate CRLF checkouts
    lines.push_back(l);
    if (p == std::string::npos) break;
    start = p + 1;
  }
  return lines;
}

std::vector<std::string> split_ws(const std::string& s) {
  std::vector<std::string> out;
  std::istringstream is(s);
  std::string t;
  while (is >> t) out.push_back(t);
  return out;
}

std::vector<TestCase> parseTests(const std::string& text) {
  std::vector<TestCase> tests;
  auto lines = split_lines(text);
  size_t idx = 0;
  while (idx < lines.size()) {
    if (lines[idx].empty()) { idx++; continue; }
    TestCase t;
    t.name = lines[idx++];
    auto r1 = split_ws(lines[idx++]);
    for (int k = 0; k < 13; k++) t.regs[k] = (uint16_t)std::stoul(r1[k], nullptr, 16);
    auto r2 = split_ws(lines[idx++]);
    t.i = (uint8_t)std::stoul(r2[0], nullptr, 16);
    t.r = (uint8_t)std::stoul(r2[1], nullptr, 16);
    t.iff1 = (uint8_t)std::stoul(r2[2]);
    t.iff2 = (uint8_t)std::stoul(r2[3]);
    t.im = (uint8_t)std::stoul(r2[4]);
    t.halted = (uint8_t)std::stoul(r2[5]);
    t.endT = (uint32_t)std::stoul(r2[6]);
    while (true) {
      auto toks = split_ws(lines[idx++]);
      if (toks[0] == "-1") break;
      int addr = (int)std::stoul(toks[0], nullptr, 16);
      std::vector<uint8_t> bytes;
      for (size_t k = 1; k < toks.size(); k++) {
        if (toks[k] == "-1") break;
        bytes.push_back((uint8_t)std::stoul(toks[k], nullptr, 16));
      }
      t.mem.emplace_back(addr, bytes);
    }
    tests.push_back(std::move(t));
  }
  return tests;
}

std::string hex4(uint16_t v) { return zxt::fmt("%04x", v); }

std::vector<std::string> runCase(const TestCase& t, bool quirks) {
  Machine m(true);
  m.cpu->block_quirks = quirks ? 1 : 0;
  for (int i = 0; i < 65536; i += 4) {
    m.mem[i] = 0xde; m.mem[i + 1] = 0xad; m.mem[i + 2] = 0xbe; m.mem[i + 3] = 0xef;
  }
  Z80* p = m.cpu;
  p->af = t.regs[0]; p->bc = t.regs[1]; p->de = t.regs[2]; p->hl = t.regs[3];
  p->af_ = t.regs[4]; p->bc_ = t.regs[5]; p->de_ = t.regs[6]; p->hl_ = t.regs[7];
  p->ix = t.regs[8]; p->iy = t.regs[9]; p->sp = t.regs[10]; p->pc = t.regs[11];
  p->wz = t.regs[12];
  p->i = t.i; p->r = t.r; p->iff1 = t.iff1; p->iff2 = t.iff2;
  p->im = t.im; p->halted = t.halted; p->tstates = 0;
  for (auto& [a, bytes] : t.mem)
    for (size_t k = 0; k < bytes.size(); k++) m.mem[a + k] = bytes[k];
  std::vector<uint8_t> initial(m.mem, m.mem + 65536);

  m.recording = true;
  z80_run(p, t.endT);

  std::vector<std::string> out;
  for (const Ev& e : m.log) {
    switch (e.kind) {
      case EvKind::Delay: out.push_back(zxt::fmt("%5d MC %s", e.t, hex4(e.addr).c_str())); break;
      case EvKind::Fetch:
      case EvKind::Read: out.push_back(zxt::fmt("%5d MR %s %02x", e.t, hex4(e.addr).c_str(), e.val)); break;
      case EvKind::Write: out.push_back(zxt::fmt("%5d MW %s %02x", e.t, hex4(e.addr).c_str(), e.val)); break;
      case EvKind::PortIn: out.push_back(zxt::fmt("%5d PR %s %02x", e.t, hex4(e.addr).c_str(), e.val)); break;
      case EvKind::PortOut: out.push_back(zxt::fmt("%5d PW %s %02x", e.t, hex4(e.addr).c_str(), e.val)); break;
    }
  }
  const Z80& c = *p;
  uint16_t rr[13] = {c.af, c.bc, c.de, c.hl, c.af_, c.bc_, c.de_, c.hl_, c.ix, c.iy, c.sp, c.pc, c.wz};
  std::string regs;
  for (int k = 0; k < 13; k++) { if (k) regs += " "; regs += hex4(rr[k]); }
  out.push_back(regs);
  out.push_back(zxt::fmt("%02x %02x %d %d %d %d %d", c.i, c.r, c.iff1, c.iff2, c.im, c.halted, c.tstates));
  int k = 0;
  while (k < 65536) {
    if (m.mem[k] == initial[k]) { k++; continue; }
    std::string s = zxt::fmt("%04x ", k);
    while (k < 65536 && m.mem[k] != initial[k]) { s += zxt::fmt("%02x ", m.mem[k]); k++; }
    out.push_back(s + "-1");
  }
  return out;
}

std::vector<std::string> normalise(const std::vector<std::string>& lines) {
  std::vector<std::string> res;
  for (auto& l : lines) {
    auto parts = split_ws(l);
    if (parts.size() == 3 && (parts[1] == "PC" || parts[1] == "MC")) {
      char* e1; char* e2;
      unsigned long a = std::strtoul(parts[2].c_str(), &e1, 16);
      long t = std::strtol(parts[0].c_str(), &e2, 10);
      if (*e1 == 0 && *e2 == 0 && a <= 0xFFFF) {
        res.push_back(zxt::fmt("%5d MC %s", (int)t, hex4((uint16_t)((a & 0x3FFF) | 0x4000)).c_str()));
        continue;
      }
    }
    res.push_back(l);
  }
  return res;
}

std::map<std::string, std::vector<std::string>> expectedBlocks(const std::string& text) {
  std::map<std::string, std::vector<std::string>> res;
  std::vector<std::string> cur;
  bool have = false;
  std::string name;
  for (auto& l : split_lines(text)) {
    if (l.empty()) {
      if (have) res[name] = cur;
      have = false; cur.clear();
    } else if (!have) { name = l; have = true; }
    else cur.push_back(l);
  }
  if (have) res[name] = cur;
  return res;
}

void runAll(bool quirks, const std::set<std::string>& allowedDiffs) {
  std::string inText, expText;
  REQUIRE(zxt::read_text(zx_resource("fuse_tests.in"), inText));
  REQUIRE(zxt::read_text(zx_resource("fuse_tests.expected"), expText));
  auto tests = parseTests(inText);
  auto expected = expectedBlocks(expText);
  CHECK(tests.size() > 1300);
  std::vector<std::string> failed;
  for (auto& t : tests) {
    auto got = normalise(runCase(t, quirks));
    auto it = expected.find(t.name);
    auto exp = normalise(it == expected.end() ? std::vector<std::string>{} : it->second);
    if (got != exp) {
      if (allowedDiffs.count(t.name)) continue;
      failed.push_back(t.name);
      if (failed.size() <= 5) {
        std::string g = "?", e = "?";
        for (size_t k = 0; k < std::min(got.size(), exp.size()); k++)
          if (got[k] != exp[k]) { g = got[k]; e = exp[k]; break; }
        FAIL_CHECK("FUSE test " << t.name << ": got " << g << " expected " << e
                                << " (lines " << got.size() << "/" << exp.size() << ")");
      }
    }
  }
  std::printf("FUSE: %zu/%zu tests passed (quirks=%d)\n", tests.size() - failed.size(), tests.size(), quirks);
  std::string list;
  for (size_t k = 0; k < failed.size() && k < 20; k++) list += failed[k] + " ";
  CHECK_MESSAGE(failed.empty(), failed.size() << " FUSE tests failed: " << list);
}

}  // namespace

// 100% of the FUSE vectors with the plain (Fuse) block-instruction flags.
TEST_CASE("FuseTests: testFuseVectorsPlain") { runAll(false, {}); }

// With real-silicon repeat flags (default), only the repeating block-instruction vectors may differ.
TEST_CASE("FuseTests: testFuseVectorsWithBlockQuirks") {
  runAll(true, {"edb2_1", "edb3_1", "edb9_2", "edbb_1", "edba_1"});
}
