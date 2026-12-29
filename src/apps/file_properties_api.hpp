#pragma once
#include "apps/file_dialog_api.hpp"
#include "apps/file_open.hpp"
#include "core/file_properties.hpp"

namespace os::user {
inline uint32_t fileDetails(const Path& p,FileDetails& out){const StatRequest r{address(p.text()),address(&out)};return invoke(Call::FileDetails,address(&r));}
inline uint32_t propertyRead(const Path& p,void* data,uint32_t bytes,uint32_t& got){const ReadRequest r{address(p.text()),address(data),bytes,address(&got),0,0};return invoke(Call::FileRead,address(&r));}
inline bool isShortcut(const Path& p){return app::file_open::extension(p.name(),".LNK");}
inline bool editableShortcut(const Path& p,const FileInfo& f){return isShortcut(p) && !(f.flags&(Directory|ReadOnly|Hidden|System)) && !app::systemPath(p) && !app::recyclePath(p);}
// Read-only clients may inspect; the original client alone can apply a link
// edit using its own write capability and a pre-dialog content version.
#if defined(_MSC_VER)
__declspec(noinline)
#elif defined(__GNUC__)
__attribute__((noinline))
#endif
inline uint32_t showFileProperties(const Path& p,bool* changed=nullptr){
    if(changed)*changed=false;
    if(!p.drive())return BadArgument;
    ModalRequest q{};ModalResponse reply{};q.kind=ModalProperties;
    if(!modalCopy(q.path,sizeof q.path,p.text()))return BadArgument;
    FileDetails f{};auto rc=fileDetails(p,f);if(rc!=Ok)return rc;
    FileVersion expected{};
    if((invoke(Call::Capabilities)&WriteFiles) && editableShortcut(p,f.info) && f.info.size<properties::LinkCapacity){
        char data[properties::LinkCapacity];uint32_t got=0;
        const ReadVersionRequest read{address(p.text()),address(data),sizeof data,address(&got),address(&expected)};
        if(invoke(Call::FileReadVersion,address(&read))==Ok)q.name[0]='1';
    }
    const ModalRunRequest request{address(&q),address(&reply)};
    rc=invoke(Call::ModalRun,address(&request));if(rc!=Ok)return rc;
    if(reply.status==FileDialogError)return Unavailable;
    if(reply.status!=FileDialogAccept)return Ok;
    if(!q.name[0])return Denied;
    Path target;if(Path::parse(reply.path,target)!=Error::ok || target.root() || isShortcut(target))return BadArgument;
    FileDetails targetDetails{};rc=fileDetails(target,targetDetails);if(rc!=Ok)return rc;
    // Recheck current flags, not just the pre-dialog copy.
    if((rc=fileDetails(p,f))!=Ok)return rc;if(!editableShortcut(p,f.info))return Denied;
    char data[properties::LinkCapacity];const auto bytes=properties::linkBytes(target,data);if(!bytes)return BadArgument;
    FileVersion next{};const SaveVersionRequest save{address(p.text()),address(data),bytes,address(&expected),address(&next),0};
    rc=invoke(Call::FileSaveVersion,address(&save));if(rc==Ok){if(changed)*changed=true;log("PROPERTIES SHORTCUT SAVED\r\n");}return rc;
}
}
