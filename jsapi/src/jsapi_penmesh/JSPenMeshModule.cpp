#include "jqutil_v2/jqutil.h"
#include "jsmodules/JSCModuleExtension.h"
#include "jquick_config.h"

using namespace JQUTIL_NS;

namespace penmesh_jsapi {
extern void penmesh_init(JQModuleEnv *env);
static std::vector<std::string> exportList = {"penmesh"};
static int module_init(JSContext *ctx, JSModuleDef *m)
{
    JQuick::sp<JQModuleEnv> env = JQModuleEnv::CreateModule(ctx, m, "penmesh");
    penmesh_init(env.get()); env->setModuleExportDone(JS_UNDEFINED, exportList); return 0;
}
DEF_MODULE_LOAD_FUNC_EXPORT(penmesh, module_init, exportList)
}

extern "C" JQUICK_EXPORT void custom_init_jsapis()
{
    registerCModuleLoader("penmesh", &penmesh_jsapi::penmesh_module_load);
}
