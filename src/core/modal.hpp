#pragma once
#include "core/user_calls.hpp"
namespace os::user {
// Fixed wire records: only copies, never user pointers shared with a child.
enum ModalKind : uint32_t { ModalOpen=1, ModalSave=2, ModalOpenWith=3, ModalChooseApplication=4, ModalProperties=5 };
struct ModalRequest {
    uint32_t kind,width,height;
    char path[MaxPath],name[MaxPath],filter[96],extensions[96];
};
struct ModalResponse {
    int32_t status;
    uint32_t option; // replace for Save, remember for Open With
    char path[MaxPath];
};
struct ModalRunRequest {uint32_t request,out;};
static_assert(sizeof(ModalRequest)==3276 && sizeof(ModalResponse)==1544,"modal wire records");
}
