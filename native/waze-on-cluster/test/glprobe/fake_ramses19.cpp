// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* A stand-in for the unit's libramses 19, only the 15 functions woc-glprobe
 * calls (test/glprobe/glprobe_test.sh), declared here with the same names
 * and parameter types (so the same symbols) as abi/include/ramses19, whose
 * classes only the library may construct. Effects of GLSL ES 3.10 and up
 * are refused with an error on the console as the unit's library logs it,
 * glslang's message on the lines under it; every
 * other is made. It logs more than a pipe holds at start. */
#include <stdint.h>
#include <stdio.h>

#include <string>

namespace {
std::string fs;
char effect_storage[256];
}

namespace ramses {
typedef uint32_t status_t;
struct resourceCacheFlagTag;
template <typename T, typename Tag> struct StronglyTypedValue { T value; };
class Resource;
class Effect;
class StatusObject { public: ~StatusObject(); };
class RamsesFrameworkConfig {
public:
    RamsesFrameworkConfig(int32_t, const char *const *);
    ~RamsesFrameworkConfig();
    void setDLTApplicationID(const char *);
    void setDLTApplicationDescription(const char *);
    void setPeriodicLogsEnabled(bool);
};
class RamsesFramework {
public:
    explicit RamsesFramework(const RamsesFrameworkConfig &);
    ~RamsesFramework();
};
class EffectDescription {
public:
    EffectDescription();
    status_t setVertexShader(const char *);
    status_t setFragmentShader(const char *);
};
class RamsesClient {
public:
    RamsesClient(const char *, RamsesFramework &);
    ~RamsesClient();
    Effect *createEffect(const EffectDescription &, StronglyTypedValue<unsigned int, resourceCacheFlagTag>, const char *);
    status_t destroy(const Resource &);
};

StatusObject::~StatusObject() {}
RamsesFrameworkConfig::RamsesFrameworkConfig(int32_t, const char *const *) {}
RamsesFrameworkConfig::~RamsesFrameworkConfig() {}
void RamsesFrameworkConfig::setDLTApplicationID(const char *) {}
void RamsesFrameworkConfig::setDLTApplicationDescription(const char *) {}
void RamsesFrameworkConfig::setPeriodicLogsEnabled(bool) {}
RamsesFramework::RamsesFramework(const RamsesFrameworkConfig &)
{
    for (int i = 0; i < 3000; i++)
        printf("12345.678 [ Info  ] ramses.Framework     | starting up, line %d of a long start\n", i);
    fflush(stdout);
}
RamsesFramework::~RamsesFramework() {}
EffectDescription::EffectDescription() {}
status_t EffectDescription::setVertexShader(const char *) { return 0; }
status_t EffectDescription::setFragmentShader(const char *s)
{
    fs = s;
    return 0;
}
RamsesClient::RamsesClient(const char *, RamsesFramework &) {}
RamsesClient::~RamsesClient() {}
Effect *RamsesClient::createEffect(const EffectDescription &, StronglyTypedValue<unsigned int, resourceCacheFlagTag>,
                                   const char *name)
{
    if (fs.find("#version 310") != std::string::npos || fs.find("#version 320") != std::string::npos) {
        printf("12345.700 [ Error ] ramses.Client        | RamsesClient::createEffect  Failed to create effect resource (name: '%s') :\n"
               "GlslEffect(%s): ERROR: 0:1: '' : version not supported\n"
               "\n"
               "12345.701 [ Info  ] ramses.Client        | an unrelated line\n", name, name);
        fflush(stdout);
        return nullptr;
    }
    return reinterpret_cast<Effect *>(effect_storage);
}
status_t RamsesClient::destroy(const Resource &) { return 0; }
}  // namespace ramses
