#include "vrr/core/PracticePlan.hpp"
#include "vrr/core/ScoreV2.hpp"
#include "vrr/core/AtomicOutputFile.hpp"
#include "vrr/core/HumanLock.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <type_traits>

namespace vrr::core {
namespace {
using Bytes = std::vector<uint8_t>;
using View = std::span<const uint8_t>;
constexpr size_t kMaxBytes = 256 * 1024 * 1024;
constexpr std::string_view kMagic = "VRRSCORE";
constexpr std::array<std::string_view, 8> kTags{"META","SCNE","KEYS","PLAN","PKTS","CUTS","HITS","APLY"};
constexpr std::array<std::string_view, 4> kPaths{"Static","LegacySine","CoverPeek","ReactiveADAD"};
constexpr std::array<std::string_view, 4> kTrackers{"None","Perfect","HumanLockV1","CausalTrackerV1"};
constexpr std::array<std::string_view, 2> kLights{"BrightNeutral","DarkStress"};

void Check(bool ok, const char* message) { if (!ok) throw std::invalid_argument(message); }
void Text(Bytes& b, std::string_view s) { b.insert(b.end(), s.begin(), s.end()); }
std::string_view String(View b) { return b.empty() ? std::string_view{} : std::string_view(reinterpret_cast<const char*>(b.data()), b.size()); }
template<class T> void Put(Bytes& b, T v) {
    if constexpr (std::is_same_v<T, double>) {
        static_assert(std::numeric_limits<double>::is_iec559 && sizeof(double) == 8);
        Put(b, std::bit_cast<uint64_t>(v));
    } else {
        auto u = static_cast<std::make_unsigned_t<T>>(v);
        for (size_t i = 0; i < sizeof(T); ++i) b.push_back(static_cast<uint8_t>(u >> (8*i)));
    }
}
struct Reader {
    View b;
    View Take(size_t n) {
        Check(n <= b.size(), "truncated score");
        const auto v = b.first(n);
        b = b.subspan(n);
        return v;
    }
    template<class T> T Get() {
        if constexpr (std::is_same_v<T, double>) {
            const auto v = std::bit_cast<double>(Get<uint64_t>());
            Check(std::isfinite(v), "non-finite binary64");
            return v;
        } else {
            uint64_t u = 0;
            const auto v = Take(sizeof(T));
            for (size_t i = 0; i < sizeof(T); ++i) u |= uint64_t{v[i]} << (8*i);
            return std::bit_cast<T>(static_cast<std::make_unsigned_t<T>>(u));
        }
    }
};
std::array<double*, 14> SceneFloats(ScoreScene& s) {
    return {&s.track.speed,&s.track.baseX,&s.track.y,&s.track.z,&s.track.amp,&s.track.omega,&s.track.phase,
            &s.radius,&s.eyeX,&s.eyeY,&s.eyeZ,&s.yaw0,&s.pitch0,&s.fov4x3};
}
std::array<double*, 6> MetaFloats(ScoreMetaV2& m) {
    return {&m.sensitivity,&m.mYaw,&m.mPitch,&m.configuredHz,&m.observedHz,&m.activeHz};
}
bool Utf8(std::string_view text) {
    for (size_t i = 0; i < text.size();) {
        const auto c = static_cast<uint8_t>(text[i++]);
        if (c < 0x80) continue;
        const unsigned n = c < 0xe0 ? 1u : c < 0xf0 ? 2u : 3u;
        if (c < 0xc2 || c > 0xf4 || i+n > text.size()) return false;
        uint32_t cp = c & (0x7fu >> (n+1));
        for (unsigned j = 0; j < n; ++j) {
            const auto d = static_cast<uint8_t>(text[i++]);
            if ((d & 0xc0) != 0x80) return false;
            cp = (cp << 6) | (d & 0x3f);
        }
        if ((n == 2 && cp < 0x800) || (n == 3 && cp < 0x10000) || cp > 0x10ffff ||
            (cp >= 0xd800 && cp <= 0xdfff)) return false;
    }
    return true;
}
std::string Hex(uint64_t n) {
    std::string s(16, '0');
    for (size_t i = 16; i; n >>= 4) s[--i] = "0123456789abcdef"[n & 15];
    return s;
}
template<class T> std::string Number(T v) {
    char buf[64];
    const auto [end, ec] = std::to_chars(buf, buf + sizeof(buf), v);
    Check(ec == std::errc{}, "PLAN number cannot be serialized");
    return {buf, end};
}
std::string PlanText(PathKind kind, const ScorePlan& p) {
    std::string s = "{\"schema\":1,\"path\":\"";
    s += kPaths.at(static_cast<size_t>(kind));
    s += "\",\"tracker\":\""; s += kTrackers.at(static_cast<size_t>(p.tracker));
    s += "\",\"motionSeed\":\"" + Hex(p.motionSeed) + "\",\"moveVersion\":1,\"lighting\":\"";
    s += kLights.at(static_cast<size_t>(p.lighting));
    s += "\",\"params\":[";
    for (size_t i = 0; i < p.params.size(); ++i) { if (i) s += ','; s += Number(p.params[i]); }
    s += "],\"walls\":[";
    for (size_t i = 0; i < p.walls.size(); ++i) {
        if (i) s += ',';
        s += '[';
        for (double v : p.walls[i].bounds) s += Number(v) + ',';
        s += Number(p.walls[i].material) + ']';
    }
    s += "],\"events\":[";
    for (size_t i = 0; i < p.events.size(); ++i) {
        if (i) s += ',';
        const auto& e = p.events[i];
        s += '[' + Number(e.t) + ',' + Number(e.id) + ',' + Number(e.type) + ']';
    }
    return s + "],\"digest\":\"0000000000000000\"}";
}
struct PlanReader {
    std::string_view s;
    bool Eat(std::string_view literal) {
        if (!s.starts_with(literal)) return false;
        s.remove_prefix(literal.size());
        return true;
    }
    void Need(std::string_view literal) { Check(Eat(literal), "invalid PLAN grammar or key order"); }
    template<class T> T Num() {
        Check(!s.empty(), "truncated PLAN number");
        T v{};
        const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
        Check(ec == std::errc{}, "invalid PLAN number");
        if constexpr (std::is_same_v<T, double>) Check(std::isfinite(v), "non-finite PLAN number");
        const auto n = static_cast<size_t>(end - s.data());
        Check(s.substr(0,n) == Number(v), "noncanonical PLAN number");
        s.remove_prefix(n);
        return v;
    }
    uint64_t ReadHex() {
        Check(s.size() >= 16, "truncated PLAN hex");
        uint64_t v = 0;
        const auto [end, ec] = std::from_chars(s.data(), s.data()+16, v, 16);
        Check(ec == std::errc{} && end == s.data()+16 && s.substr(0,16) == Hex(v), "invalid PLAN hex");
        s.remove_prefix(16);
        return v;
    }
    template<class F> void Array(size_t max, F item) {
        Need("[");
        if (Eat("]")) return;
        size_t count = 0;
        do { Check(++count <= max, "oversize PLAN array"); item(); } while (Eat(","));
        Need("]");
    }
    template<size_t N> size_t Enum(const std::array<std::string_view, N>& names) {
        Need("\"");
        for (size_t i = 0; i < names.size(); ++i) if (Eat(names[i])) { Need("\""); return i; }
        throw std::invalid_argument("invalid PLAN enum");
    }
};
uint64_t Digest(View scene, View keys, std::string_view plan) {
    uint64_t h = 0xcbf29ce484222325ULL;
    for (auto v : {String(scene), String(keys), plan}) {
        for (size_t i = 0; i < v.size(); ++i) {
            const auto c = v.data() == plan.data() && i >= v.size()-18 && i < v.size()-2 ? '0' : v[i];
            h = (h ^ static_cast<uint8_t>(c)) * 0x100000001b3ULL;
        }
    }
    return h;
}
void ReadPlan(ScoreDocument& d, View scene, View keys, View plan) {
    PlanReader r{String(plan)};
    auto& p = d.plan;
    r.Need("{\"schema\":1,\"path\":");
    Check(r.Enum(kPaths) == static_cast<size_t>(d.scene.track.kind), "PLAN path disagrees with SCNE");
    r.Need(",\"tracker\":"); p.tracker = static_cast<ScoreTracker>(r.Enum(kTrackers));
    r.Need(",\"motionSeed\":\""); p.motionSeed = r.ReadHex();
    r.Need("\",\"moveVersion\":1,\"lighting\":"); p.lighting = static_cast<ScoreLighting>(r.Enum(kLights));
    r.Need(",\"params\":"); r.Array(23, [&]{ p.params.push_back(r.Num<double>()); });
    r.Need(",\"walls\":"); r.Array(1, [&] {
        ScoreWall w{};
        r.Need("[");
        for (auto& v : w.bounds) { v = r.Num<double>(); r.Need(","); }
        w.material = r.Num<uint32_t>(); r.Need("]"); p.walls.push_back(w);
    });
    r.Need(",\"events\":"); r.Array(kMaxScoreRecords, [&] {
        r.Need("["); const auto t = r.Num<int64_t>(); r.Need(",");
        const auto id = r.Num<uint32_t>(); r.Need(",");
        const auto type = r.Num<uint32_t>(); r.Need("]"); p.events.push_back({t,id,type});
    });
    r.Need(",\"digest\":\""); p.digest = r.ReadHex(); r.Need("\"}");
    Check(r.s.empty() && p.digest == Digest(scene, keys, String(plan)), "PLAN digest or size mismatch");
}
void Validate(const ScoreDocument& d) {
    Check(d.version == 2 && d.qpcHz && d.durationTicks >= 0 && d.originQpc <= INT64_MAX - d.durationTicks,
          "invalid score clock");
    Check(d.packets.size() <= kMaxScoreRecords && d.cuts.size() <= kMaxScoreRecords &&
          d.keys.size() <= kMaxScoreRecords && d.hits.size() <= kMaxScoreRecords && d.plan.events.size() <= kMaxScoreRecords,
          "score record count exceeds limit");
    auto m = d.meta;
    for (auto v : MetaFloats(m)) Check(std::isfinite(*v) && *v >= 0, "invalid META float");
    Check(m.sensitivity > 0 && m.mYaw > 0 && m.mPitch > 0 &&
          std::isfinite(m.sensitivity*m.mYaw*INT32_MAX*static_cast<double>(kMaxScoreRecords)) &&
          std::isfinite(m.sensitivity*m.mPitch*INT32_MAX) && (m.quality & ~63u) == 0 &&
          (!m.dropped || (m.quality & Overflow)) && m.name.size() <= 4096 && Utf8(m.name), "invalid META");
    auto s = d.scene;
    for (auto v : SceneFloats(s)) Check(std::isfinite(*v), "invalid SCNE float");
    const auto kind = static_cast<size_t>(s.track.kind);
    Check(s.track.version == 1 && kind < 4 && (s.targetId < 3 || s.targetId == UINT32_MAX) && s.faction < 2 &&
          s.layout < 4 && s.aspect < 5 && s.width && s.height && !(s.flags & ~511u) && s.track.speed > 0 &&
          s.radius > 0 && std::abs(s.pitch0) <= 85 && s.fov4x3 > 0 && s.fov4x3 < 180, "invalid SCNE");
    Check((kind >= 2) == !d.keys.empty(), "KEYS presence disagrees with path");
    for (size_t i = 0; i < d.keys.size(); ++i) {
        const auto& k = d.keys[i];
        Check(k.kind < 4 && k.segment.begin < k.segment.end && std::isfinite(k.segment.x0) &&
              std::isfinite(k.segment.v0) && std::isfinite(k.segment.a) &&
              (!i || d.keys[i-1].segment.end <= k.segment.begin), "invalid KEYS segment");
    }
    const auto& p = d.plan;
    const auto tracker = static_cast<size_t>(p.tracker);
    Check(tracker < 4 && static_cast<size_t>(p.lighting) < 2 && (tracker != 2 || kind == 1) &&
          (tracker != 3 || kind == 3) && p.params.size() == (tracker == 2 ? 23u : tracker == 3 ? 7u : 0u), "invalid PLAN combination");
    for (auto v : p.params) Check(v > 0 && std::isfinite(v), "invalid PLAN parameter");
    if (tracker == 3) Check(std::equal(p.params.begin(),p.params.end(),kCausalTrackerV1.begin()), "invalid CausalTrackerV1 parameters");
    Check(kind < 2 ? s.layout < 2 : s.layout == kind && (tracker == 0 || tracker == 3), "path/layout or tracker mismatch");
    if (tracker == 2) {
        for (size_t i : {5u, 8u, 13u}) Check(p.params[i] <= p.params[i+1] && p.params[i+1] <= p.params[i+2] && p.params[i] < p.params[i+2], "invalid PLAN triangle");
        for (size_t i : {11u, 16u, 18u}) Check(p.params[i] < p.params[i+1], "invalid PLAN range");
    }
    Check(p.walls.size() == (kind == 2 ? 1u : 0u), "invalid PLAN wall count");
    if (kind == 2) {
        const auto& w = p.walls.front();
        const auto z = .75 * s.track.z;
        const std::array<double,6> expected{-.9,0,z-.05,.9,2.4,z+.05};
        Check(w.material == 11, "invalid CoverPeek wall material");
        for (size_t i = 0; i < 6; ++i) Check(std::abs(w.bounds[i]-expected[i]) < 1e-9, "invalid CoverPeek wall bounds");
        for (size_t i = 0; i < 3; ++i) Check(w.bounds[i] < w.bounds[i+3], "empty CoverPeek wall");
    }
    Check(!d.cuts.empty(), "missing origin cut");
    const auto& zero = d.cuts.front();
    Check(!zero.cutTick && zero.lastSeq == kEmptySequence && !zero.contentId && !zero.sceneElapsedNs, "invalid origin cut");
    uint32_t mouse = 0, keyboard = 0;
    uint8_t held = static_cast<uint8_t>(s.flags & 15);
    int64_t tick = 0;
    for (size_t i = 0; i < d.packets.size(); ++i) {
        const auto& b = d.packets[i];
        Check(b.seq == i && b.tick >= tick && b.tick <= d.durationTicks && !(b.flags & ~7u) &&
              b.wasd < 16 && static_cast<unsigned>(b.kind) < 4 && !(b.buttons & ~1023u), "invalid PKTS record");
        tick = b.tick;
        if (b.kind == PacketKind::Mouse) {
            const bool ambiguous = (b.buttons & (b.buttons >> 1) & 0x155u) != 0;
            Check(b.device && !(b.flags & Repeat) && ambiguous == !!(b.flags & Ambiguous), "invalid mouse packet");
            if (b.flags & Applied) { if (!mouse) mouse = b.device; Check(mouse == b.device, "multiple applied mice"); }
        } else {
            Check(!b.dx && !b.dy && !b.buttons && !(b.flags & Ambiguous), "nonzero unused packet fields");
            if (b.kind == PacketKind::Keyboard) {
                Check(b.device && (!(b.flags & Repeat) || b.wasd == held), "invalid keyboard packet");
                if (b.flags & Applied) { if (!keyboard) keyboard = b.device; Check(keyboard == b.device, "multiple applied keyboards"); }
            } else Check(!b.device && !b.flags, "invalid control packet");
        }
        if (b.flags & Applied) {
            Check(tracker == 0 && (b.kind == PacketKind::Keyboard || held == b.wasd), "input overlaps tracker or invalid WASD state");
            held = b.wasd;
        }
    }
    Check(!mouse || mouse != keyboard, "mouse and keyboard IDs overlap");
    uint64_t prefix = 0;
    for (size_t i = 1; i < d.cuts.size(); ++i) {
        const auto& c = d.cuts[i]; const auto& prev = d.cuts[i-1];
        const auto n = PrefixLength(c.lastSeq);
        Check(c.contentId == i && c.cutTick >= prev.cutTick && c.cutTick <= d.durationTicks &&
              c.sceneElapsedNs >= prev.sceneElapsedNs && n >= prefix && n <= d.packets.size() &&
              (!n || d.packets[static_cast<size_t>(n-1)].tick <= c.cutTick), "invalid CUTS prefix or time");
        prefix = n;
    }
    Check(prefix == d.packets.size() && d.cuts.back().cutTick == d.durationTicks, "score is not sealed at last cut");
    for (size_t i = 0; i < p.events.size(); ++i) {
        const auto& e = p.events[i];
        Check(e.t >= 0 && e.t <= d.cuts.back().sceneElapsedNs && e.type < 4 &&
              (!i || std::tie(p.events[i-1].t,p.events[i-1].id) < std::tie(e.t,e.id)), "invalid PLAN event order or time");
    }
    for (size_t i = 0; i < d.hits.size(); ++i) {
        const auto& h = d.hits[i];
        Check(h.seq < d.packets.size() && (h.targetId < 3 || (h.targetId == UINT32_MAX && h.result == 0)) && h.result < 3 &&
              (!i || d.hits[i-1].seq < h.seq), "invalid HITS reference");
        const auto& b = d.packets[static_cast<size_t>(h.seq)];
        Check(b.tick == h.tick && b.kind == PacketKind::Mouse && (b.flags & Applied) && (b.buttons & 1), "HITS requires applied left down");
    }
}
void Chunk(Bytes& file, size_t index, const Bytes& payload) {
    Check(file.size() + 16 + payload.size() + 4 <= kMaxBytes, "score too large");
    Text(file, kTags[index]); Put<uint16_t>(file,1); Put<uint16_t>(file,index == 6 ? 0 : 1);
    Put(file,static_cast<uint64_t>(payload.size())); file.insert(file.end(),payload.begin(),payload.end());
}
size_t Count(View b, size_t stride) {
    Check(b.size() % stride == 0 && b.size()/stride <= kMaxScoreRecords, "invalid record block length");
    return b.size()/stride;
}
} // namespace

bool EncodeScoreV2(const ScoreDocument& d, Bytes& out, std::string& error) {
    try {
        Validate(d);
        Bytes file, payload, scene, keys;
        Text(file,kMagic); Put<uint32_t>(file,2); Put<uint32_t>(file,64); Put<uint32_t>(file,0);
        Put<uint32_t>(file,5u + !d.keys.empty() + (!d.hits.empty() || !d.keys.empty()));
        Put(file,d.qpcHz); Put(file,d.originQpc); Put(file,d.durationTicks);
        Put(file,static_cast<uint64_t>(d.packets.size())); Put<uint64_t>(file,0);
        auto m = d.meta;
        Put(payload,m.dpi); for (auto v : MetaFloats(m)) Put(payload,*v);
        Put(payload,m.quality); Put(payload,m.dropped); Put(payload,static_cast<uint32_t>(m.name.size())); Text(payload,m.name);
        Chunk(file,0,payload);
        auto s = d.scene;
        for (auto v : {s.track.version,static_cast<uint32_t>(s.track.kind),s.targetId,s.faction,s.layout,s.aspect}) Put(scene,v);
        Put(scene,s.track.seed); Put(scene,s.track.anim0); for (auto v : SceneFloats(s)) Put(scene,*v);
        Put(scene,s.width); Put(scene,s.height); Put(scene,s.flags); Chunk(file,1,scene);
        if (!d.keys.empty()) {
            Put(keys,static_cast<uint32_t>(d.keys.size()));
            for (const auto& k : d.keys) {
                const auto& a = k.segment;
                Put(keys,a.begin); Put(keys,a.end); Put(keys,a.x0); Put(keys,a.v0); Put(keys,a.a); Put(keys,a.eventId); Put(keys,k.kind);
            }
            Chunk(file,2,keys);
        }
        auto plan = PlanText(s.track.kind,d.plan);
        plan.replace(plan.size()-18,16,Hex(Digest(scene,keys,plan)));
        Chunk(file,3,Bytes(plan.begin(),plan.end()));
        payload.clear(); payload.reserve(d.packets.size()*40);
        for (const auto& p : d.packets) {
            Put(payload,p.tick); Put(payload,p.seq); Put(payload,p.dx); Put(payload,p.dy); Put(payload,p.device);
            Put(payload,p.buttons); Put(payload,p.wasd); Put(payload,static_cast<uint8_t>(p.kind)); Put(payload,p.flags); Put<uint32_t>(payload,0);
        }
        Chunk(file,4,payload); payload.clear(); payload.reserve(d.cuts.size()*32);
        for (const auto& c : d.cuts) { Put(payload,c.cutTick); Put(payload,c.lastSeq); Put(payload,c.contentId); Put(payload,c.sceneElapsedNs); }
        Chunk(file,5,payload);
        if (!d.hits.empty() || !d.keys.empty()) {
            payload.clear();
            for (const auto& h : d.hits) { Put(payload,h.tick); Put(payload,h.seq); Put(payload,h.targetId); Put(payload,h.result); }
            Chunk(file,6,payload);
        }
        const auto size = static_cast<uint64_t>(file.size()+4);
        for (unsigned j = 0; j < 8; ++j) file[56+j] = static_cast<uint8_t>(size >> (8*j));
        Put(file,ScoreCrc32(file)); out = std::move(file); error.clear(); return true;
    } catch (const std::exception& e) { error = e.what(); return false; }
}

bool DecodeScoreV2(View bytes, ScoreDocument& out, std::string& error) {
    try {
        Check(bytes.size() >= 68 && bytes.size() <= kMaxBytes, "invalid score size");
        Reader r{bytes.first(bytes.size()-4)}, crc{bytes.last(4)};
        Check(ScoreCrc32(r.b) == crc.Get<uint32_t>(), "score CRC mismatch");
        Check(String(r.Take(8)) == kMagic && r.Get<uint32_t>() == 2 && r.Get<uint32_t>() == 64 &&
              r.Get<uint32_t>() == 0, "invalid v2 header");
        const auto n = r.Get<uint32_t>();
        ScoreDocument d;
        d.qpcHz = r.Get<uint64_t>(); d.originQpc = r.Get<int64_t>(); d.durationTicks = r.Get<int64_t>();
        const auto packetCount = r.Get<uint64_t>();
        Check(n <= 64 && packetCount <= kMaxScoreRecords && r.Get<uint64_t>() == bytes.size(), "invalid v2 header sizes");
        std::array<View,7> chunks{};
        std::array<bool,7> seen{};
        std::vector<std::string_view> tags;
        for (uint32_t i = 0; i < n; ++i) {
            const auto tag = String(r.Take(4));
            const auto schema = r.Get<uint16_t>(), flags = r.Get<uint16_t>();
            const auto length = r.Get<uint64_t>();
            Check(!(flags & ~1u) && length <= r.b.size() &&
                  std::all_of(tag.begin(), tag.end(), [](char c){ return c >= ' ' && c <= '~'; }), "invalid block header");
            Check(std::find(tags.begin(),tags.end(),tag) == tags.end(), "duplicate block"); tags.push_back(tag);
            const auto idx = static_cast<size_t>(std::find(kTags.begin(),kTags.end(),tag)-kTags.begin());
            const auto payload = r.Take(static_cast<size_t>(length));
            Check(idx != 7, "APLY is not a v2 block");
            if (idx >= chunks.size()) { Check(!(flags & 1), "unknown required block"); continue; }
            Check(schema == 1 && (idx == 6 || (flags & 1)), "invalid recognized block schema/flags");
            chunks[idx] = payload; seen[idx] = true;
        }
        Check(r.b.empty() && seen[0] && seen[1] && seen[3] && seen[4] && seen[5], "missing block or trailing bytes");
        Reader m{chunks[0]}, s{chunks[1]}, k{chunks[2]}, p{chunks[4]}, c{chunks[5]}, h{chunks[6]};
        d.meta.dpi = m.Get<uint32_t>(); for (auto v : MetaFloats(d.meta)) *v = m.Get<double>();
        d.meta.quality = m.Get<uint32_t>(); d.meta.dropped = m.Get<uint64_t>();
        const auto nameLen = m.Get<uint32_t>(); Check(nameLen <= 4096, "oversize META name"); d.meta.name = String(m.Take(nameLen));
        auto& scene = d.scene;
        scene.track.version = s.Get<uint32_t>(); const auto kind = s.Get<uint32_t>(); Check(kind <= 3, "unknown trajectory kind");
        scene.track.kind = static_cast<PathKind>(kind); scene.targetId = s.Get<uint32_t>();
        if (scene.targetId < 3) scene.track.id = static_cast<MovingTargetId>(scene.targetId);
        scene.faction = s.Get<uint32_t>(); scene.layout = s.Get<uint32_t>(); scene.aspect = s.Get<uint32_t>();
        scene.track.seed = s.Get<uint64_t>(); scene.track.anim0 = s.Get<int64_t>(); for (auto v : SceneFloats(scene)) *v = s.Get<double>();
        scene.width = s.Get<uint32_t>(); scene.height = s.Get<uint32_t>(); scene.flags = s.Get<uint32_t>();
        Check(m.b.empty() && s.b.empty() && seen[2] == (kind >= 2), "META/SCNE size or KEYS presence mismatch");
        if (seen[2]) {
            const auto count = k.Get<uint32_t>(); Check(count == Count(k.b,48), "KEYS count mismatch");
            d.keys.reserve(count);
            for (uint32_t i = 0; i < count; ++i)
                d.keys.push_back({{k.Get<int64_t>(),k.Get<int64_t>(),k.Get<double>(),k.Get<double>(),k.Get<double>(),k.Get<uint32_t>()},k.Get<uint32_t>()});
        }
        ReadPlan(d,chunks[1],chunks[2],chunks[3]);
        Check(packetCount == Count(p.b,40), "PKTS count mismatch");
        d.packets.reserve(static_cast<size_t>(packetCount));
        for (uint64_t i = 0; i < packetCount; ++i) {
            d.packets.push_back({p.Get<int64_t>(),p.Get<uint64_t>(),p.Get<int32_t>(),p.Get<int32_t>(),p.Get<uint32_t>(),
                p.Get<uint16_t>(),p.Get<uint8_t>(),static_cast<PacketKind>(p.Get<uint8_t>()),p.Get<uint32_t>()});
            Check(!p.Get<uint32_t>(), "nonzero PKTS reserved field");
        }
        const auto cuts = Count(c.b,32), hits = Count(h.b,24);
        d.cuts.clear(); d.cuts.reserve(cuts); d.hits.reserve(hits);
        for (size_t i = 0; i < cuts; ++i) d.cuts.push_back({c.Get<int64_t>(),c.Get<uint64_t>(),c.Get<uint64_t>(),c.Get<int64_t>()});
        for (size_t i = 0; i < hits; ++i) d.hits.push_back({h.Get<int64_t>(),h.Get<uint64_t>(),h.Get<uint32_t>(),h.Get<uint32_t>()});
        Validate(d); out = std::move(d); error.clear(); return true;
    } catch (const std::exception& e) { error = e.what(); return false; }
}

bool LoadScoreDocument(const std::filesystem::path& path, ScoreDocument& d, std::string& error) {
    try {
        std::ifstream in(path,std::ios::binary | std::ios::ate);
        const auto size = in.tellg();
        Check(size >= 12 && size <= static_cast<std::streamoff>(kMaxBytes), "cannot open score or invalid file size");
        std::array<uint8_t,12> head{};
        Check(static_cast<bool>(in.seekg(0).read(reinterpret_cast<char*>(head.data()),static_cast<std::streamsize>(head.size()))), "cannot read score header");
        Reader r{head}; Check(String(r.Take(8)) == kMagic, "bad score magic");
        const auto version = r.Get<uint32_t>();
        if (version == 1) {
            in.close(); ScoreDocument v1; v1.version = 1;
            if (!LoadVrrScorePath(path,v1.legacy,&error)) return false;
            d = std::move(v1); return true;
        }
        Check(version == 2, "unsupported score version");
        Bytes b(static_cast<size_t>(size));
        Check(static_cast<bool>(in.seekg(0).read(reinterpret_cast<char*>(b.data()),static_cast<std::streamsize>(b.size()))), "cannot read score");
        return DecodeScoreV2(b,d,error);
    } catch (const std::exception& e) { error = e.what(); return false; }
}

bool SaveScoreV2(const std::filesystem::path& path, const ScoreDocument& d, std::string* error) {
    std::string message;
    Bytes b;
    if (EncodeScoreV2(d,b,message)) {
        AtomicOutputFile out(path);
        out.Stream().write(reinterpret_cast<const char*>(b.data()),static_cast<std::streamsize>(b.size()));
        if (out.Commit(message)) { if (error) error->clear(); return true; }
    }
    if (error) *error = std::move(message);
    return false;
}

bool CanReplay(const ScoreDocument& d) {
    if (d.version == 1) return !d.legacy.samples.empty();
    if (d.cuts.empty()) return false;
    const auto kind = d.scene.track.kind;
    const auto tracker = d.plan.tracker;
    const auto bounded = std::max(d.cuts.back().sceneElapsedNs,TickToNs(d.durationTicks,d.qpcHz)) <= ToTimeNs(600);
    if (kind == PathKind::CoverPeek || kind == PathKind::ReactiveADAD) {
        return !d.keys.empty() && d.scene.layout == static_cast<uint32_t>(kind) &&
            d.plan.walls.size() == (kind == PathKind::CoverPeek ? 1u : 0u) &&
            (tracker == ScoreTracker::None || (kind == PathKind::ReactiveADAD && bounded &&
                tracker == ScoreTracker::CausalTrackerV1 && d.packets.empty() &&
                std::equal(d.plan.params.begin(),d.plan.params.end(),kCausalTrackerV1.begin(),kCausalTrackerV1.end())));
    }
    return d.scene.layout <= 1 && tracker != ScoreTracker::CausalTrackerV1 &&
           (tracker != ScoreTracker::HumanLockV1 || (kind == PathKind::LegacySine && bounded &&
               d.plan.params.size() == HumanProfile{}.values.size()));
}
void ScoreReplay::ResetPose(const ScoreDocument& d) {
    const auto& s = d.scene;
    pose_ = {s.yaw0,s.pitch0,s.eyeX,s.eyeZ,static_cast<uint8_t>(s.flags & 15),static_cast<uint8_t>((s.flags >> 4) & 31)};
    next_ = 0; eventTime_ = 0;
}
void ScoreReplay::Reset(const ScoreDocument& d) {
    ResetPose(d);
    track_ = {}; lock_.reset(); causal_.reset(); evaluable_ = CanReplay(d);
    if (!evaluable_ || d.version == 1) return;
    try {
        auto spec = d.scene.track;
        if (d.scene.targetId < 3) spec.id = static_cast<MovingTargetId>(d.scene.targetId);
        // Turning events are only needed for the passive HumanLock evaluator.
        std::vector<Segment> keys;
        keys.reserve(d.keys.size());
        for (const auto& k : d.keys) keys.push_back(k.segment);
        track_ = Compile(spec,keys,0);
        track_.duration = std::max(d.cuts.back().sceneElapsedNs,TickToNs(d.durationTicks,d.qpcHz));
        if (d.plan.tracker == ScoreTracker::CausalTrackerV1) {
            causal_ = BakeCausalTracker(track_,{d.scene.eyeX,d.scene.eyeY,d.scene.eyeZ},d.plan.motionSeed,track_.duration);
        } else if (d.plan.tracker != ScoreTracker::None) {
            HumanParams p; p.eyeX = d.scene.eyeX; p.eyeY = d.scene.eyeY; p.eyeZ = d.scene.eyeZ;
            if (d.plan.tracker == ScoreTracker::HumanLockV1) {
                std::copy(d.plan.params.begin(),d.plan.params.end(),p.profile.values.begin());
                lock_ = MakeLockPlan(spec,LockStyle::HumanLockV1,d.plan.motionSeed,track_.duration,p);
            } else lock_ = LockPlan{LockStyle::Perfect,d.plan.motionSeed,track_,p,{}};
        }
    } catch (const std::invalid_argument&) { evaluable_ = false; }
}
ReplaySample ScoreReplay::ApplyPrefix(const ScoreDocument& d, uint64_t count, TimeNs integrationEnd, TimeNs sceneTime) {
    ReplaySample s; s.elapsed = sceneTime; s.evaluable = evaluable_;
    if (!evaluable_) return s;
    if (count < next_ || integrationEnd < eventTime_) ResetPose(d);
    const bool practice = !d.keys.empty();
    for (; next_ < count; ++next_) {
        const auto& p = d.packets[static_cast<size_t>(next_)];
        if (!(p.flags & Applied)) continue;
        const auto t = TickToNs(p.tick,d.qpcHz);
        if (!practice) IntegrateMovement(pose_,Seconds(t-eventTime_));
        ApplyPacket(pose_,p,d.meta.sensitivity,d.meta.mYaw,d.meta.mPitch); eventTime_ = t;
    }
    s.camera = pose_;
    if (!practice) IntegrateMovement(s.camera,Seconds(integrationEnd-eventTime_));
    s.lastSeq = count ? count-1 : kEmptySequence;
    s.target = Evaluate(track_,sceneTime); s.target.radius = d.scene.radius; s.target.enabled = d.scene.targetId != UINT32_MAX;
    if (practice) s.practice = PracticeScene(d.scene.track.kind,
        d.plan.walls.empty() ? std::nullopt : std::optional{d.plan.walls.front()},s.target);
    if (causal_) {
        const auto camera = QueryCausalTracker(*causal_,sceneTime);
        s.camera.yaw = camera.yaw; s.camera.pitch = camera.pitch;
    } else if (lock_) {
        const auto sample = QueryLock(*lock_,sceneTime);
        s.camera.yaw = sample.yawDeg; s.camera.pitch = sample.pitchDeg;
    }
    return s;
}
ReplaySample ScoreReplay::AtCut(const ScoreDocument& d, size_t index) {
    if (d.cuts.empty()) return {};
    index = std::min(index,d.cuts.size()-1);
    const auto& cut = d.cuts[index];
    auto sample = ApplyPrefix(d,PrefixLength(cut.lastSeq),TickToNs(cut.cutTick,d.qpcHz),cut.sceneElapsedNs);
    if (index == 0 && sample.evaluable && !lock_ && !causal_) {
        sample.camera.yaw = d.scene.yaw0; sample.camera.pitch = d.scene.pitch0;
    }
    return sample;
}
ReplaySample ScoreReplay::At(const ScoreDocument& d, TimeNs t, ReplayClock clock) {
    if (d.version == 1) {
        ReplaySample sample; sample.evaluable = evaluable_;
        const auto end = ToTimeNs(d.legacy.DurationSec()); sample.elapsed = std::clamp<TimeNs>(t,0,end);
        for (const auto& p : d.legacy.samples) {
            if (p.timestampUs > static_cast<uint64_t>(sample.elapsed)/1000) break;
            sample.camera.yaw += p.dx * (d.legacy.meta.sensitivity * d.legacy.meta.mYaw);
            // v1 accumulated positive device Y, then inverted for the camera.
            sample.camera.pitch += p.dy * (d.legacy.meta.sensitivity * d.legacy.meta.mYaw);
            sample.camera.wasd = p.wasdMask;
        }
        sample.camera.pitch = std::clamp(-sample.camera.pitch,-85.,85.);
        return sample;
    }
    if (!evaluable_) return {};
    if (clock == ReplayClock::OriginalCuts) {
        if (t <= 0) return AtCut(d,0);
        const auto it = std::upper_bound(d.cuts.begin(),d.cuts.end(),t,[](auto x,const auto& c){ return x < c.sceneElapsedNs; });
        return AtCut(d,static_cast<size_t>(it - d.cuts.begin() - 1));
    }
    t = std::clamp<TimeNs>(t,0,TickToNs(d.durationTicks,d.qpcHz));
    const auto it = std::upper_bound(d.packets.begin(),d.packets.end(),t,[&](auto x,const auto& p){ return x < TickToNs(p.tick,d.qpcHz); });
    return ApplyPrefix(d,static_cast<uint64_t>(it-d.packets.begin()),t,t);
}
ReplaySample ReplayAt(const ScoreDocument& d, TimeNs t, ReplayClock c) {
    ScoreReplay player; player.Reset(d); return player.At(d,t,c);
}

} // namespace vrr::core
