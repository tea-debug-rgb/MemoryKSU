#include "tools.h"
#include "script/scheduler.h"
#include "script/manifest.h"
#include "pattern/memory_api.h"
#include "mem/regions.h"
#include "util/files.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <optional>
#include <stdexcept>
#include <utility>
#include <sys/stat.h>
#include <unistd.h>

namespace memk::mcp {
namespace {
uint32_t rotate(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }
void shaBlock(std::array<uint32_t, 8>& h, const unsigned char* data) {
    static constexpr uint32_t k[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    uint32_t w[64];
    for (unsigned i=0;i<16;++i) w[i]=(uint32_t(data[4*i])<<24)|(uint32_t(data[4*i+1])<<16)|(uint32_t(data[4*i+2])<<8)|data[4*i+3];
    for (unsigned i=16;i<64;++i) {
        const uint32_t a=w[i-15], b=w[i-2];
        w[i]=w[i-16]+(rotate(a,7)^rotate(a,18)^(a>>3))+w[i-7]+(rotate(b,17)^rotate(b,19)^(b>>10));
    }
    auto s=h;
    for(unsigned i=0;i<64;++i) {
        const uint32_t t=s[7]+(rotate(s[4],6)^rotate(s[4],11)^rotate(s[4],25))+((s[4]&s[5])^(~s[4]&s[6]))+k[i]+w[i];
        const uint32_t u=(rotate(s[0],2)^rotate(s[0],13)^rotate(s[0],22))+((s[0]&s[1])^(s[0]&s[2])^(s[1]&s[2]));
        for(unsigned j=7;j>0;--j) s[j]=s[j-1];
        s[4]+=t; s[0]=t+u;
    }
    for(unsigned i=0;i<8;++i) h[i]+=s[i];
}
Json schema(std::string type) { return Json::dict({{"type",Json::string(std::move(type))}}); }
Json objectSchema(std::map<std::string,Json> properties, std::vector<Json> required={}) {
    return Json::dict({{"type",Json::string("object")},{"properties",Json::dict(std::move(properties))},
        {"required",Json::list(std::move(required))},{"additionalProperties",Json::booleanValue(false)}});
}
Json boundedInteger(int64_t lo, int64_t hi) { auto s=schema("integer"); s.object["minimum"]=Json::integer(lo);s.object["maximum"]=Json::integer(hi);return s; }
Json addressSchema() { return Json::dict({{"oneOf",Json::list({schema("string"),boundedInteger(0,9007199254740991LL)})},
    {"description",Json::string("Unsigned decimal or 0x hex address; strings preserve 64-bit precision.")}}); }
}
// FIPS 180-4 SHA-256: https://csrc.nist.gov/pubs/fips/180-4/upd1/final
std::string contentHash(std::string_view text) {
    std::array<uint32_t,8> h={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    size_t position=0;
    while(text.size()-position>=64) { shaBlock(h,reinterpret_cast<const unsigned char*>(text.data()+position));position+=64; }
    unsigned char tail[128]{};const size_t rest=text.size()-position;
    if(rest)memcpy(tail,text.data()+position,rest);tail[rest]=0x80;
    const size_t padded=rest<56?64:128;const uint64_t bits=uint64_t(text.size())*8;
    for(unsigned i=0;i<8;++i) tail[padded-1-i]=static_cast<unsigned char>(bits>>(i*8));
    shaBlock(h,tail);if(padded==128)shaBlock(h,tail+64);
    static constexpr char hex[]="0123456789abcdef";std::string out;out.reserve(64);
    for(uint32_t word:h)for(int n=28;n>=0;n-=4)out+=hex[(word>>n)&15];return out;
}
// Verified against https://modelcontextprotocol.io/specification/2026-07-28/server/tools
Json toolResult(Json value, bool error) {
    return Json::dict({{"resultType",Json::string("complete")},{"content",Json::list({Json::dict({
        {"type",Json::string("text")},{"text",Json::string(value.dump())}})})},{"isError",Json::booleanValue(error)}});
}
Json toolSchemas() {
    Json out=Json::list();
    const auto add=[&](const char* name,const char* description,Json input){out.array.push_back(Json::dict({
        {"name",Json::string(name)},{"description",Json::string(description)},{"inputSchema",std::move(input)}}));};
    auto text=schema("string");
    add("script_install","Submit complete manifest/source for mandatory root user review. Never runs or approves code.",objectSchema({{"manifest",text},{"source",text}},{Json::string("manifest"),Json::string("source")}));
    add("script_list","List installed scripts and actual user grants.",objectSchema({}));
    for(const char* name:{"script_run","script_stop","script_status"})add(name,
        std::string_view(name)=="script_run"?"Run an enabled, reviewed script with its own live mcp-run grant.":"Stop a script safely or inspect its status.",
        objectSchema({{"name",text}},{Json::string("name")}));
    const std::map<std::string,Json> common={{"package",text},{"pid",boundedInteger(1,2147483647)}};
    auto props=common;props["address"]=addressSchema();props["length"]=boundedInteger(1,1u<<20);
    add("mem_read","Read approved package memory; new permission requests fail pending explicit user review.",objectSchema(props,{Json::string("package"),Json::string("pid"),Json::string("address"),Json::string("length")}));
    props=common;props["address"]=addressSchema();props["data"]=text;
    add("mem_write","Write strict hex bytes with mcp-agent permission checks, pinned process identity and durable write-ahead logging.",objectSchema(props,{Json::string("package"),Json::string("pid"),Json::string("address"),Json::string("data")}));
    props=common;props["pattern"]=text;props["opts"]=objectSchema({{"start",addressSchema()},{"end",addressSchema()},
        {"max_bytes",boundedInteger(1,16u<<20)},{"max_results",boundedInteger(1,1024)},
        {"module",text},{"path",text},{"prot",text},{"backed",text},{"min_size",addressSchema()},{"max_size",addressSchema()},
        {"readable",schema("boolean")},{"writable",schema("boolean")},{"executable",schema("boolean")},
        {"shared",schema("boolean")},{"anonymous",schema("boolean")},{"access",text}});
    add("mem_scan","Bounded strict hex/wildcard signature scan of approved package memory.",objectSchema(props,{Json::string("package"),Json::string("pid"),Json::string("pattern")}));
    props=common;props["address"]=addressSchema();props["module"]=text;props["length"]=boundedInteger(1,4096);props["mask"]=text;
    add("mem_export","Export module-relative offset (module) or signature (length and optional mask). Read only.",objectSchema(props,{Json::string("package"),Json::string("pid"),Json::string("address")}));
    add("api_docs","Read only packaged documentation by category or function; no device paths.",objectSchema({{"category",text},{"function",text}}));
    add("docs_search","Fuzzy search packaged documentation only.",objectSchema({{"query",text}},{Json::string("query")}));
    return Json::dict({{"resultType",Json::string("complete")},{"tools",std::move(out)}});
}
}

namespace memk::script {
namespace {
using mcp::Json;
constexpr const char* kReviewDirectory="/data/adb/memoryksu/state";
constexpr size_t kReviewLimit=1800u<<10;
Json errorResult(const std::string& reason){return mcp::toolResult(Json::dict({{"error",Json::string(reason)}}),true);}
Reply bad(const std::string& reason){return {false,Json::dict({{"ok",Json::booleanValue(false)},{"error",Json::string(reason)}}).dump()};}
Reply good(Json data=Json::null()){return {true,Json::dict({{"ok",Json::booleanValue(true)},{"data",std::move(data)}}).dump()};}
bool unsignedValue(const Json* value,uint64_t& number,bool address=false){
    if(!value || (!value->is(Json::Kind::Number)&&!(address&&value->is(Json::Kind::String))))return false;
    std::string_view text=value->text;int base=10;
    if(address && (text.starts_with("0x")||text.starts_with("0X"))){text.remove_prefix(2);base=16;}
    if(text.empty())return false;const auto r=std::from_chars(text.data(),text.data()+text.size(),number,base);
    return r.ec==std::errc{}&&r.ptr==text.data()+text.size();
}
bool decimalText(std::string_view value,uint64_t& out){
    if(value.empty())return false;
    const auto result=std::from_chars(value.data(),value.data()+value.size(),out);
    return result.ec==std::errc{}&&result.ptr==value.data()+value.size();
}
const std::string* stringField(const Json& value,const char* key){const auto* v=value.get(key);return v&&v->is(Json::Kind::String)?&v->text:nullptr;}
bool keys(const Json& obj,std::initializer_list<std::string_view> allowed){
    if(!obj.is(Json::Kind::Object))return false;
    for(const auto& [key,value]:obj.object){(void)value;if(std::find(allowed.begin(),allowed.end(),key)==allowed.end())return false;}return true;
}
bool unpack(std::string_view bundle,Manifest& manifest,std::string_view& manifestText,std::string_view& source,std::string& error){
    const size_t nl=bundle.find('\n');uint64_t length=0;
    if(nl==std::string_view::npos||!decimalText(bundle.substr(0,nl),length)||length>65536||length>bundle.size()-nl-1){error="invalid pending bundle";return false;}
    manifestText=bundle.substr(nl+1,static_cast<size_t>(length));source=bundle.substr(nl+1+length);
    if(source.size()>(1u<<20)||source.find('\0')!=std::string_view::npos||!validUtf8(source)){error="source must be UTF-8 without NUL and at most 1 MiB";return false;}
    return parseManifest(manifestText,manifest,error);
}
std::string diffText(std::string_view oldText,std::string_view newText){
    if(oldText==newText)return "No textual changes.";
    size_t prefix=0;while(prefix<oldText.size()&&prefix<newText.size()&&oldText[prefix]==newText[prefix])++prefix;
    while(prefix && oldText[prefix-1]!='\n')--prefix;
    size_t suffix=0;while(suffix<oldText.size()-prefix&&suffix<newText.size()-prefix&&oldText[oldText.size()-1-suffix]==newText[newText.size()-1-suffix])++suffix;
    const auto render=[](std::string_view text,const char* marker){std::string out;size_t pos=0;while(pos<text.size()&&out.size()<7000){const size_t end=text.find('\n',pos);out+=marker;out+=displayText(text.substr(pos,end==std::string_view::npos?text.size()-pos:end-pos),std::min<size_t>(2000,7000-out.size()));out+='\n';pos=end==std::string_view::npos?text.size():end+1;}if(pos<text.size())out+="[diff truncated; complete new manifest/source shown separately]\n";return out;};
    return "--- previous bundle\n+++ requested bundle\n"+render(oldText.substr(prefix,oldText.size()-prefix-suffix),"- ")+render(newText.substr(prefix,newText.size()-prefix-suffix),"+ ");
}
Json parsed(const std::string& text){Json value;std::string error;if(!mcp::parseJson(text,value,error))return Json::null();return value;}
}
void Scheduler::setDocsDirectory(std::string directory){std::lock_guard<std::mutex> lock(managerMutex_);docsDirectory_=std::move(directory);}
bool Scheduler::auditMcp(std::string_view event,std::string_view detail,std::string& error){return activity_.record(event,"mcp-agent",detail,error);}
bool Scheduler::pendingScript(const std::string& name)const{return std::any_of(reviews_.begin(),reviews_.end(),[&](const auto& pair){return pair.second.kind=="script"&&pair.second.name==name;});}
Json Scheduler::reviewsJson(){
    Json list=Json::list();
    for(const auto& [id,r]:reviews_){
        const auto grants=store_.grants(r.name);Json targets=Json::list();
        for(const auto& target:r.manifest.targets){const auto request=r.manifest.requested.find(target),grant=grants.packages.find(target);
            targets.array.push_back(Json::dict({{"package",Json::string(target)},{"requested",Json::integer(request==r.manifest.requested.end()?0:request->second)},
                {"granted",Json::integer(grant==grants.packages.end()?0:grant->second)}}));}
        std::string_view manifestText,source;Manifest ignored;std::string error;
        if(r.kind=="script")unpack(r.bundle,ignored,manifestText,source,error);
        std::string old;
        const auto existing=entries_.find(r.name);
        if(existing!=entries_.end()) {
            // Read only our own installed bundle; a failure is displayed, never silently treated as a new script.
            if(!readRegular(std::string(kScriptsDir)+"/"+r.name+"/bundle",1114136,old,error))old="[previous bundle unavailable: "+error+"]";
        }
        list.array.push_back(Json::dict({{"id",Json::string(id)},{"revision",Json::string(r.revision)},{"contentHash",Json::string(r.revision.substr(0,64))},
            {"kind",Json::string(r.kind)},{"name",Json::string(r.name)},{"description",Json::string(r.manifest.description)},
            {"targets",std::move(targets)},{"capabilitiesRequested",Json::integer(r.manifest.capabilities)},{"runtimeSeconds",Json::integer(r.manifest.runtimeSeconds)},
            {"diff",Json::string(r.kind=="script"?diffText(old,r.bundle):"User approval applies only to the listed package bits; failed requests are never replayed.")},
            {"source",Json::string(std::string(source))},{"manifest",Json::string(std::string(manifestText))}}));
    }return list;
}
bool Scheduler::saveReviews(std::string& error){
    Json records=Json::list();for(const auto& [id,r]:reviews_){Json packages=Json::dict();for(const auto& [pkg,bits]:r.manifest.requested)packages.object[pkg]=Json::integer(bits);
        records.array.push_back(Json::dict({{"id",Json::string(id)},{"revision",Json::string(r.revision)},{"kind",Json::string(r.kind)},
            {"name",Json::string(r.name)},{"bundle",Json::string(r.bundle)},{"base",Json::string(r.baseHash)},{"packages",std::move(packages)}}));}
    const auto text=records.dump();if(text.size()>kReviewLimit||reviewsJson().dump().size()>kReviewLimit){error="pending reviews exceed complete-display limit; reject a review first";return false;}
    return writeAtomic(kReviewDirectory,"reviews.json",text,error);
}
bool Scheduler::loadReviews(std::string& error){
    struct stat status{};const std::string path=std::string(kReviewDirectory)+"/reviews.json";
    if(lstat(path.c_str(),&status)!=0){if(errno==ENOENT)return true;error="cannot inspect pending reviews";return false;}
    if(!S_ISREG(status.st_mode)||status.st_uid!=0||(status.st_mode&07777)!=0600||status.st_nlink!=1){error="unsafe pending review file";return false;}
    std::string text;Json list;if(!readRegular(path,kReviewLimit,text,error)||!mcp::parseJson(text,list,error))return false;
    if(!list.is(Json::Kind::Array)||list.array.size()>32){error="invalid pending review collection";return false;}
    for(const auto& value:list.array){
        const auto* id=stringField(value,"id");const auto* revision=stringField(value,"revision");const auto* kind=stringField(value,"kind");
        const auto* name=stringField(value,"name");const auto* bundle=stringField(value,"bundle");const auto* base=stringField(value,"base");const auto* packages=value.get("packages");
        if(!keys(value,{"id","revision","kind","name","bundle","base","packages"})||!id||!revision||!kind||!name||!bundle||!base||!packages||
            !validScriptName(*id)||revision->size()>256||!validScriptName(*name)||(*kind!="script"&&*kind!="memory")||!packages->is(Json::Kind::Object)){error="invalid pending review record";return false;}
        Review r{*id,*revision,*kind,*name,*bundle,*base,{}};
        if(r.kind=="script"){
            std::string_view mt,source;
            if(r.name=="mcp-agent"){error="reserved identity in pending script";return false;}
            if(!unpack(r.bundle,r.manifest,mt,source,error))return false;
            if(r.manifest.name!=r.name||!r.revision.starts_with(mcp::contentHash(r.bundle)+"-")){
                error="pending script identity or content revision mismatch";return false;
            }
            if(pendingScript(r.name)){error="duplicate pending script";return false;}
        }else{
            if(r.name!="mcp-agent"||!r.bundle.empty()||packages->object.empty()||packages->object.size()>16){error="invalid memory review";return false;}
            r.manifest.name="mcp-agent";r.manifest.description="Agent memory permission request";
            for(const auto& [pkg,bitsValue]:packages->object){uint64_t bits=0;if(!validPackageName(pkg)||!unsignedValue(&bitsValue,bits)||bits<1||bits>3){error="invalid memory request bits";return false;}r.manifest.targets.push_back(pkg);r.manifest.requested[pkg]=static_cast<unsigned>(bits);}
        }
        if(!reviews_.emplace(r.id,std::move(r)).second){error="duplicate review id";return false;}
    }
    if(reviewsJson().dump().size()>kReviewLimit){error="pending reviews exceed display bound";return false;}
    // Validate the entire durable collection before changing any existing approvals.
    for(const auto& [id,review]:reviews_){
        (void)id;if(review.kind=="script"&&!removeGrants(review.name,error))return false;
    }
    return true;
}
Reply Scheduler::reviewCommand(const std::vector<std::string>& args){
    if(args[0]=="reviews")return args.size()==1?good(reviewsJson()):bad("reviews takes no arguments");
    if(args.size()<3)return bad("review action needs id and revision");const auto found=reviews_.find(args[1]);
    if(found==reviews_.end()||found->second.revision!=args[2])return bad("stale or unknown review; reload before deciding");
    std::string error;Review review=found->second;
    if(args[0]=="review-reject"){
        if(args.size()!=3)return bad("review-reject needs only id and revision");
        if(!activity_.record("review-reject",review.name,"review="+review.id+"; revision="+review.revision,error))return bad(error);
        reviews_.erase(found);if(!saveReviews(error)){reviews_[review.id]=std::move(review);return bad(error);}return good();
    }
    if(args.size()<4||args.size()>20)return bad("review-approve needs capabilityBits and optional package=bits");
    uint64_t capabilities=0;if(!decimalText(args[3],capabilities)||(capabilities&~uint64_t(review.manifest.capabilities))!=0)return bad("capabilities must be a requested subset");
    perms::ScriptGrants approved;approved.capabilities=static_cast<unsigned>(capabilities);
    for(size_t i=4;i<args.size();++i){const size_t eq=args[i].find('=');uint64_t bits=0;const std::string pkg=args[i].substr(0,eq);
        const auto requested=review.manifest.requested.find(pkg);
        const unsigned requestedBits=requested==review.manifest.requested.end()?0u:requested->second;
        if(eq==std::string::npos||!validPackageName(pkg)||
            std::find(review.manifest.targets.begin(),review.manifest.targets.end(),pkg)==review.manifest.targets.end()||
            !decimalText(std::string_view(args[i]).substr(eq+1),bits)||bits>3||
            (bits&~uint64_t(requestedBits))!=0||!approved.packages.emplace(pkg,static_cast<unsigned>(bits)).second)return bad("invalid, duplicate or unrequested package bits");}
    for(auto it=approved.packages.begin();it!=approved.packages.end();)if(it->second==0)it=approved.packages.erase(it);else ++it;
    if(review.kind=="script"){
        const auto current=entries_.find(review.name);const std::string base=current==entries_.end()?"":current->second.contentHash;
        if(base!=review.baseHash)return bad("installed script changed since submission; request a fresh review");
    }
    std::string approvalDetail="review="+review.id+"; revision="+review.revision+"; capabilities="+args[3];
    for(size_t i=4;i<args.size();++i)approvalDetail+="; "+args[i];
    if(!activity_.record("review-approve",review.name,approvalDetail,error))return bad(error);
    if(review.kind=="script"){
        std::string installed;if(!installBundle(review.bundle,installed,error))return bad(error);
        // Persist a new base before granting so an interrupted approval stays fail-closed and can be reviewed again.
        reviews_.at(review.id).baseHash=entries_.at(installed).contentHash;
        if(!saveReviews(error))return bad(error);
        if(!setGrants(installed,approved,error))return bad(error);
    }else{
        auto replacement=store_.grants("mcp-agent");replacement.enabled=true;
        for(const auto& [pkg,bits]:review.manifest.requested){(void)bits;replacement.packages.erase(pkg);}
        for(const auto& [pkg,bits]:approved.packages)replacement.packages[pkg]=bits;
        if(!setGrants("mcp-agent",replacement,error))return bad(error);
    }
    reviews_.erase(review.id);
    if(!saveReviews(error)){reviews_[review.id]=std::move(review);return bad("approval saved but review cleanup failed: "+error);}
    return good();
}
bool Scheduler::requestMemory(const std::string& package,unsigned bits,std::string& error){
    const auto granted=store_.grants("mcp-agent");const auto current=granted.packages.find(package);
    if(granted.enabled&&current!=granted.packages.end()&&(current->second&bits)==bits)return true;
    const std::string id="memory-"+mcp::contentHash(package).substr(0,32);auto previous=reviews_.find(id);std::optional<Review> old;
    if(previous!=reviews_.end())old=previous->second;
    if(!old&&reviews_.size()>=32){error="pending review limit reached";return false;}
    Review r;r.id=id;r.kind="memory";r.name="mcp-agent";r.manifest.name=r.name;r.manifest.description="Agent memory permission request";
    r.manifest.targets.push_back(package);r.manifest.requested[package]=bits|(current==granted.packages.end()?0:current->second)|(old?old->manifest.requested.at(package):0);
    if(old&&old->manifest.requested==r.manifest.requested){error="permission denied: memory review pending; failed request will not be replayed";return false;}
    r.revision=mcp::contentHash(package+"="+std::to_string(r.manifest.requested.at(package)))+"-"+uniqueId();reviews_[id]=r;
    if(!saveReviews(error)){if(old)reviews_[id]=*old;else reviews_.erase(id);return false;}
    if(!activity_.record("review-request","mcp-agent","review="+id+"; package="+package+"; requested="+std::to_string(r.manifest.requested.at(package)),error))return false;
    error="permission denied: user memory review required; request was not executed";return false;
}
Json Scheduler::mcpCall(std::string_view method,const Json& params,const std::function<bool()>& authorized){
    std::string error;
    if(!authorized||!authorized())return errorResult("MCP enabled period expired; pair again");
    if(method=="tools/list"){
        if(!keys(params,{"_meta","cursor"})||params.get("cursor"))throw std::invalid_argument("unsupported tool-list parameters or cursor");
        return mcp::toolSchemas();
    }
    if(method!="tools/call"||!keys(params,{"name","arguments","_meta"}))throw std::invalid_argument("unsupported MCP operation");
    const auto* name=stringField(params,"name");const Json emptyArguments=Json::dict();
    const auto* args=params.get("arguments");if(!args)args=&emptyArguments;
    if(!name||name->size()>64||!args->is(Json::Kind::Object))throw std::invalid_argument("tool name and object arguments are required");
    std::string detail="tool="+*name;
    if(const auto* script=stringField(*args,"name"))detail+="; script="+displayText(*script,128);
    if(const auto* package=stringField(*args,"package"))detail+="; package="+displayText(*package,255);
    if(const auto* pid=args->get("pid");pid&&pid->is(Json::Kind::Number))detail+="; pid="+displayText(pid->text,32);
    if(!activity_.record("mcp-tool","mcp-agent",detail,error))return errorResult(error);
    Json result=callTool(*name,*args,authorized);
    const auto* failed=result.get("isError");
    if(failed&&failed->boolean&&!activity_.record("denied","mcp-agent","tool="+*name,error))return errorResult(error);
    return result;
}
Json Scheduler::callTool(const std::string& name,const Json& args,const std::function<bool()>& authorized){
    std::string error;
    if(!authorized||!authorized())return errorResult("MCP enabled period expired; pair again");
    if(name=="api_docs"||name=="docs_search")return docsTool(name,args);
    std::unique_lock<std::mutex> manager(managerMutex_);
    // Recheck admission after waiting for administrative state, including token rotation.
    if(!authorized())return errorResult("MCP enabled period expired; pair again");
    if(name=="script_install"){
        const auto* manifestText=stringField(args,"manifest");const auto* source=stringField(args,"source");
        if(!keys(args,{"manifest","source"})||!manifestText||!source||manifestText->size()>65536||source->size()>(1u<<20))return errorResult("manifest and source strings exceed bounds or are missing");
        Review r;r.bundle=std::to_string(manifestText->size())+"\n"+*manifestText+*source;std::string_view mt,st;
        if(!unpack(r.bundle,r.manifest,mt,st,error))return errorResult(error);
        r.name=r.manifest.name;if(r.name=="mcp-agent")return errorResult("mcp-agent is reserved");
        Host validator;ScriptContext context;std::atomic_bool canceled{false};context.stopRequested=&canceled;context.deadline=std::chrono::steady_clock::time_point::max();
        if(!validator.create(std::move(context),error)||!validator.validate(*source,error))return errorResult(error);
        const auto existing=entries_.find(r.name);r.baseHash=existing==entries_.end()?"":existing->second.contentHash;
        if(!authorized())return errorResult("MCP enabled period expired; submission was not accepted");
        const std::string hash=mcp::contentHash(r.bundle);r.id="script-"+mcp::contentHash(r.name).substr(0,32);r.kind="script";
        const auto previous=reviews_.find(r.id);std::optional<Review> old;if(previous!=reviews_.end())old=previous->second;
        if(old&&old->bundle==r.bundle&&old->baseHash==r.baseHash)return mcp::toolResult(Json::dict({{"pending",Json::booleanValue(true)},{"id",Json::string(old->id)},{"revision",Json::string(old->revision)}}));
        if(!old&&existing!=entries_.end()&&existing->second.contentHash==hash)return mcp::toolResult(Json::dict({{"unchanged",Json::booleanValue(true)},{"name",Json::string(r.name)}}));
        if(!old&&reviews_.size()>=32)return errorResult("pending review limit reached");
        if(!authorized())return errorResult("MCP enabled period expired; submission was not accepted");
        r.revision=hash+"-"+uniqueId();reviews_[r.id]=r;
        if(!saveReviews(error)){if(old)reviews_[r.id]=*old;else reviews_.erase(r.id);return errorResult(error);}
        if(existing!=entries_.end()){
            // Pending state is durable first: no crash window allows the old code to run via MCP.
            if(!removeGrants(r.name,error))return errorResult(error);stop(existing->second);
        }
        if(!activity_.record("review-request",r.name,"review="+r.id+"; revision="+r.revision,error))return errorResult(error);
        return mcp::toolResult(Json::dict({{"pending",Json::booleanValue(true)},{"id",Json::string(r.id)},{"revision",Json::string(r.revision)}}));
    }
    if(name=="script_list"){
        if(!keys(args,{})||!args.object.empty())return errorResult("script_list takes no arguments");Json list=Json::list();
        for(const auto& [id,entry]:entries_)list.array.push_back(parsed(describe(id,entry,false)));return mcp::toolResult(std::move(list));
    }
    if(name=="script_run"||name=="script_stop"||name=="script_status"){
        const auto* id=stringField(args,"name");if(!keys(args,{"name"})||!id||!validScriptName(*id)||entries_.count(*id)==0)return errorResult("unknown installed script");
        auto& entry=entries_.at(*id);
        if(name=="script_run"){
            if(pendingScript(*id))return errorResult("script has an unreviewed submission");
            perms::Engine engine(*id,entry.manifest,store_);
            if(engine.check(perms::Capability::McpRun,"",error)!=perms::Decision::Allowed)return errorResult("permission denied: "+error);
            if(!activity_.record("mcp-run",*id,"requested by mcp-agent",error)||!start(*id,error))return errorResult(error);
        }else if(name=="script_stop"){
            if(!activity_.record("mcp-stop",*id,"requested by mcp-agent",error))return errorResult(error);stop(entry);
        }
        return mcp::toolResult(parsed(describe(*id,entry)));
    }
    const bool read=name=="mem_read",write=name=="mem_write",scan=name=="mem_scan",exporting=name=="mem_export";
    if(!read&&!write&&!scan&&!exporting)throw std::invalid_argument("unknown tool");
    if((read&&!keys(args,{"package","pid","address","length"}))||(write&&!keys(args,{"package","pid","address","data"}))||
        (scan&&!keys(args,{"package","pid","pattern","opts"}))||(exporting&&!keys(args,{"package","pid","address","module","length","mask"})))return errorResult("unknown memory tool argument");
    const auto* package=stringField(args,"package");uint64_t pid=0,addr=0,length=0;
    if(!package||!validPackageName(*package)||!unsignedValue(args.get("pid"),pid)||pid<1||pid>2147483647)return errorResult("valid package and integer pid required");
    if(!scan&&!unsignedValue(args.get("address"),addr,true))return errorResult("invalid address");
    if(read&&(!unsignedValue(args.get("length"),length)||length<1||length>(1u<<20)))return errorResult("length must be 1..1048576");
    std::string bytes;
    if(write){const auto* data=stringField(args,"data");if(!data||data->empty()||data->size()>(2u<<20)||data->size()%2)return errorResult("data must be nonempty even-length strict hexadecimal, at most 1 MiB");
        const auto digit=[](char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;};bytes.reserve(data->size()/2);
        for(size_t i=0;i<data->size();i+=2){const int a=digit((*data)[i]),b=digit((*data)[i+1]);if(a<0||b<0)return errorResult("invalid hexadecimal data");bytes+=static_cast<char>((a<<4)|b);}}
    const auto* module=stringField(args,"module");const auto* mask=stringField(args,"mask");
    if(exporting){
        if(args.get("module")&&!module)return errorResult("module must be a string");
        if(module){
            if(module->empty()||module->size()>4096||module->find('\0')!=std::string::npos||args.get("length")||args.get("mask"))
                return errorResult("nonempty module export is exclusive with length/mask");
        }else{
            if(!unsignedValue(args.get("length"),length)||length<1||length>4096||(args.get("mask")&&!mask))
                return errorResult("signature length integer and optional mask string required");
            if(!pattern::validateMask(static_cast<size_t>(length),mask?*mask:"",error))return errorResult(error);
        }
    }
    const auto* patternText=stringField(args,"pattern");pattern::Options options;
    if(scan){
        if(!patternText||patternText->empty()||patternText->size()>32768)return errorResult("bounded pattern string required");
        if(const auto* opts=args.get("opts")){
            if(!keys(*opts,{"start","end","max_bytes","max_results","module","path","prot","backed","min_size","max_size",
                "readable","writable","executable","shared","anonymous","access"}))return errorResult("invalid scan options");
            uint64_t number=0;
            if(opts->get("start")){if(!unsignedValue(opts->get("start"),number,true))return errorResult("invalid scan start");options.start=number;}
            if(opts->get("end")){if(!unsignedValue(opts->get("end"),number,true))return errorResult("invalid scan end");options.end=number;}
            if(opts->get("max_bytes")){if(!unsignedValue(opts->get("max_bytes"),number)||number<1||number>(16u<<20))return errorResult("max_bytes must be 1..16777216");options.maxBytes=number;}
            if(opts->get("max_results")){if(!unsignedValue(opts->get("max_results"),number)||number<1||number>1024)return errorResult("max_results must be 1..1024");options.maxResults=number;}
            if(const auto* access=stringField(*opts,"access")){if(*access!="vm"&&*access!="mem")return errorResult("access must be vm or mem");options.access=*access=="mem"?Access::ProcMem:Access::Vm;}
            else if(opts->get("access"))return errorResult("access must be a string");
            for(const char* key:{"module","path","prot","backed"})if(opts->get(key)&&!stringField(*opts,key))return errorResult("scan filters must be strings");
            if(const auto* value=stringField(*opts,"module"))options.filter.module=*value;
            if(const auto* value=stringField(*opts,"path"))options.filter.path=*value;
            if(const auto* value=stringField(*opts,"prot"))options.filter.prot=*value;
            if(const auto* value=stringField(*opts,"backed"))options.filter.backed=*value;
            const auto flag=[&](const char* key,std::optional<bool>& target){const auto* value=opts->get(key);if(!value)return true;if(!value->is(Json::Kind::Boolean))return false;target=value->boolean;return true;};
            if(!flag("readable",options.filter.readable)||!flag("writable",options.filter.writable)||!flag("executable",options.filter.executable)||
                !flag("shared",options.filter.shared)||!flag("anonymous",options.filter.anonymous))return errorResult("scan flags must be booleans");
            if(opts->get("min_size")){if(!unsignedValue(opts->get("min_size"),number,true))return errorResult("invalid min_size");options.filter.minSize=number;}
            if(opts->get("max_size")){if(!unsignedValue(opts->get("max_size"),number,true))return errorResult("invalid max_size");options.filter.maxSize=number;}
        }
        pattern::Signature signature;
        if(!pattern::validateOptions(options,error)||!pattern::parse(*patternText,signature,error))return errorResult(error);
    }
    if(!authorized())return errorResult("MCP enabled period expired; memory request denied");
    Manifest manifest;manifest.name="mcp-agent";manifest.targets.push_back(*package);manifest.requested[*package]=write?2u:1u;
    perms::Engine engine("mcp-agent",std::move(manifest),store_);
    if(!engine.allows(write?perms::Capability::Write:perms::Capability::Read,*package)&&
        !requestMemory(*package,write?2u:1u,error))return errorResult(error);
    // Only review/grant administration needs the manager. Target syscalls and scans can
    // outlast IPC timeouts and overlay leases; never hold up either UI behind them.
    // Engine owns its manifest and checks the independently synchronized live Store.
    manager.unlock();
    ProcessInfo info;
    if(!identifyProcess(static_cast<pid_t>(pid),info,error))return errorResult(error);
    if(info.uid==0||info.package!=*package)return errorResult("target has no matching non-root verified package identity");
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
    pattern::Session session(engine,static_cast<pid_t>(pid),info.startTime,[deadline,authorized](std::string& e){
        if(!authorized()){e="MCP enabled period expired; memory operation canceled";return false;}
        if(std::chrono::steady_clock::now()<deadline)return true;e="MCP memory operation deadline exceeded";return false;
    });
    if(write){if(!session.write(addr,bytes,error))return errorResult(error);return mcp::toolResult(Json::dict({{"written",Json::integer(bytes.size())}}));}
    if(read){bytes.resize(static_cast<size_t>(length));if(!session.read(addr,bytes.data(),bytes.size(),Access::ProcMem,error))return errorResult(error);
        static constexpr char digits[]="0123456789ABCDEF";std::string out;out.reserve(bytes.size()*2);for(unsigned char c:bytes){out+=digits[c>>4];out+=digits[c&15];}
        return mcp::toolResult(Json::dict({{"address",Json::string(hex(addr))},{"data",Json::string(std::move(out))}}));}
    if(exporting){
        std::string out;
        if(module){if(!session.offset(addr,*module,out,error))return errorResult(error);}
        else if(!session.signature(addr,static_cast<size_t>(length),mask?*mask:"",out,error))return errorResult(error);
        return mcp::toolResult(Json::dict({{module?"offset":"signature",Json::string(out)}}));
    }
    std::vector<uint64_t> hits;bool truncated=false;if(!session.find(*patternText,options,hits,truncated,error))return errorResult(error);
    Json addresses=Json::list();for(uint64_t hit:hits)addresses.array.push_back(Json::string(hex(hit)));
    return mcp::toolResult(Json::dict({{"addresses",std::move(addresses)},{"truncated",Json::booleanValue(truncated)}}));
}
namespace {
// Descriptor-relative read-only traversal: every component rejects symlinks.
// https://pubs.opengroup.org/onlinepubs/9799919799/functions/open.html
// https://pubs.opengroup.org/onlinepubs/9799919799/functions/fstat.html
int openDocs(const std::string& path,std::string& error) {
    if(path.empty()||path.front()!='/'||path.back()=='/'||path.size()>4096){error="packaged docs directory is not configured";return -1;}
    int fd=open("/",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(fd<0){error="cannot open docs root";return -1;}
    size_t pos=1;
    while(pos<path.size()){
        const size_t end=path.find('/',pos);
        const std::string component=path.substr(pos,end==std::string::npos?path.size()-pos:end-pos);
        if(component.empty()||component=="."||component==".."){close(fd);error="invalid packaged docs path";return -1;}
        const int next=openat(fd,component.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
        close(fd);fd=next;
        struct stat status{};
        // Platform ancestors such as /data belong to Android, not necessarily uid 0.
        // The configured docs directory itself must be root-owned and non-writable.
        if(fd<0||fstat(fd,&status)!=0||
            (end==std::string::npos&&(status.st_uid!=0||(status.st_mode&0022)!=0))){
            if(fd>=0)close(fd);error="unsafe or unavailable packaged docs directory";return -1;
        }
        pos=end==std::string::npos?path.size():end+1;
    }
    return fd;
}
bool docName(std::string_view name){
    if(name.size()<4||name.size()>128||!name.ends_with(".md")||name.front()=='.')return false;
    for(char c:name)if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'))return false;
    return name.find("..")==std::string_view::npos;
}
bool readDoc(int directory,const std::string& name,std::string& text,std::string& error){
    Fd fd(openat(directory,name.c_str(),O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC));struct stat status{};
    if(fd.get()<0||fstat(fd.get(),&status)!=0||!S_ISREG(status.st_mode)||status.st_uid!=0||
        status.st_nlink!=1||(status.st_mode&0022)!=0||status.st_size<0||status.st_size>(512u<<10)){
        error="unsafe or unavailable packaged documentation";return false;
    }
    text.clear();text.reserve(static_cast<size_t>(status.st_size));char buffer[8192];
    for(;;){const ssize_t count=read(fd.get(),buffer,sizeof(buffer));if(count<0){if(errno==EINTR)continue;error="cannot read packaged documentation";return false;}
        if(count==0)break;if(text.size()+static_cast<size_t>(count)>(512u<<10)){error="documentation exceeds read bound";return false;}text.append(buffer,static_cast<size_t>(count));}
    if(!validUtf8(text)||text.find('\0')!=std::string::npos){error="documentation is not UTF-8 text";return false;}return true;
}
std::string folded(std::string_view value){
    std::string out;out.reserve(value.size());for(unsigned char c:value)out+=static_cast<char>(c>='A'&&c<='Z'?c+('a'-'A'):c);return out;
}
std::string categoryKey(std::string_view value){
    std::string out;for(unsigned char c:value){if(c>='A'&&c<='Z')c+='a'-'A';if((c>='a'&&c<='z')||(c>='0'&&c<='9'))out+=static_cast<char>(c);}return out;
}
struct DocHeading { size_t start,end; unsigned level; std::string_view title; };
std::vector<DocHeading> docHeadings(std::string_view text){
    std::vector<DocHeading> headings;std::vector<size_t> parents;
    char fence=0;size_t position=0;
    while(position<text.size()){
        const size_t newline=text.find('\n',position),end=newline==std::string_view::npos?text.size():newline;
        auto line=text.substr(position,end-position);
        if(!line.empty()&&line.back()=='\r')line.remove_suffix(1);
        unsigned indent=0;while(indent<3&&!line.empty()&&line.front()==' '){line.remove_prefix(1);++indent;}
        if(line.starts_with("```")||line.starts_with("~~~")){
            if(!fence)fence=line.front();else if(fence==line.front())fence=0;
        }else if(!fence&&indent==0){
            unsigned level=0;while(level<line.size()&&line[level]=='#')++level;
            if(level>0&&level<=6&&level<line.size()&&line[level]==' '){
                auto title=line.substr(level+1);
                while(!title.empty()&&title.back()==' ')title.remove_suffix(1);
                while(!parents.empty()&&headings[parents.back()].level>=level){headings[parents.back()].end=position;parents.pop_back();}
                headings.push_back({position,text.size(),level,title});parents.push_back(headings.size()-1);
            }
        }
        position=newline==std::string_view::npos?text.size():newline+1;
    }
    return headings;
}
std::string_view documentedFunction(const DocHeading& heading){
    if(heading.level!=3||!heading.title.starts_with('`'))return {};
    const size_t paren=heading.title.find('(');
    if(paren==std::string_view::npos||paren<2)return {};
    const auto name=heading.title.substr(1,paren-1);
    for(char c:name)if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='.'||c=='_'))return {};
    return name;
}
struct ApiCategory { const char* name;const char* heading; };
constexpr ApiCategory kApiCategories[]={
    {"process","Process discovery"},{"memory","Memory"},{"pattern","Patterns and exports"},
    {"typed-memory","Typed memory"},{"ptr","Pointer chains"},{"watch","Polling watches"},
    {"logs","Logging and console"},{"overlay","Overlay"},{"io","Sandboxed files"},
    {"script","Script lifecycle"},{"runtime","Runtime, types and errors"}};
std::string apiCategoryKey(std::string_view value){
    auto key=categoryKey(value);
    if(key=="proc")return "process";
    if(key=="patterns")return "pattern";
    if(key=="pointer"||key=="pointers")return "ptr";
    if(key=="watches")return "watch";
    if(key=="log"||key=="logging")return "logs";
    if(key=="ui")return "overlay";
    if(key=="sandbox")return "io";
    if(key=="typed")return "typedmemory";
    return key;
}
Json apiSection(const std::string& text,const std::vector<DocHeading>& headings,const std::string* category,const std::string* function){
    if(function){
        auto needle=folded(*function);
        if(needle.ends_with("()"))needle.resize(needle.size()-2);
        const DocHeading* selected=nullptr;std::string_view fullName;
        for(const auto& heading:headings){
            const auto candidate=documentedFunction(heading);if(candidate.empty())continue;
            const size_t dot=candidate.rfind('.');
            const auto shortName=dot==std::string_view::npos?candidate:candidate.substr(dot+1);
            if(folded(candidate)!=needle&&folded(shortName)!=needle)continue;
            if(selected)return errorResult("ambiguous API function; use its full namespace");
            selected=&heading;fullName=candidate;
        }
        if(!selected)return errorResult("function not found in packaged Lua API headings");
        const auto section=std::string_view(text).substr(selected->start,selected->end-selected->start);
        return mcp::toolResult(Json::dict({{"function",Json::string(std::string(fullName))},
            {"text",Json::string(displayText(section,64u<<10))},{"truncated",Json::booleanValue(section.size()>(64u<<10))}}));
    }
    const auto key=category?apiCategoryKey(*category):"";
    Json categories=Json::list();
    for(const auto& api:kApiCategories){
        const DocHeading* selected=nullptr;
        for(const auto& heading:headings)if(heading.level==2&&heading.title==api.heading){selected=&heading;break;}
        if(!selected)continue;
        if(category){
            if(key!=categoryKey(api.name)&&key!=categoryKey(api.heading))continue;
            const auto section=std::string_view(text).substr(selected->start,selected->end-selected->start);
            return mcp::toolResult(Json::dict({{"category",Json::string(api.name)},{"title",Json::string(api.heading)},
                {"text",Json::string(displayText(section,64u<<10))},{"truncated",Json::booleanValue(section.size()>(64u<<10))}}));
        }
        Json functions=Json::list();
        for(const auto& heading:headings)if(heading.start>selected->start&&heading.start<selected->end){
            const auto candidate=documentedFunction(heading);if(!candidate.empty())functions.array.push_back(Json::string(std::string(candidate)));
        }
        categories.array.push_back(Json::dict({{"name",Json::string(api.name)},{"title",Json::string(api.heading)},{"functions",std::move(functions)}}));
    }
    if(category)return errorResult("unknown Lua API category");
    for(const auto& heading:headings)if(heading.level==2&&heading.title=="Category index"){
        const auto section=std::string_view(text).substr(heading.start,heading.end-heading.start);
        return mcp::toolResult(Json::dict({{"categories",std::move(categories)},{"text",Json::string(std::string(section))}}));
    }
    return errorResult("packaged Lua API category index unavailable");
}
bool nearWord(std::string_view a,std::string_view b){
    // One insertion/deletion/substitution; bounded query tokens, no quadratic matrix.
    if(a.size()+1<b.size()||b.size()+1<a.size())return false;
    size_t i=0,j=0;unsigned differences=0;
    while(i<a.size()&&j<b.size()){
        if(a[i]==b[j]){++i;++j;continue;}
        if(++differences>1)return false;
        if(a.size()>=b.size())++i;
        if(b.size()>=a.size())++j;
    }
    return differences+(i<a.size()||j<b.size())<=1;
}
std::vector<std::string> queryWords(std::string_view text){
    std::vector<std::string> out;size_t pos=0;
    while(pos<text.size()){
        while(pos<text.size()&&!((text[pos]>='a'&&text[pos]<='z')||(text[pos]>='0'&&text[pos]<='9')))++pos;
        const size_t start=pos;while(pos<text.size()&&((text[pos]>='a'&&text[pos]<='z')||(text[pos]>='0'&&text[pos]<='9')))++pos;
        if(pos>start)out.emplace_back(text.substr(start,pos-start));
    }return out;
}
}
Json Scheduler::docsTool(const std::string& name,const Json& args){
    const auto* category=stringField(args,"category");const auto* function=stringField(args,"function");const auto* query=stringField(args,"query");
    if(name=="api_docs"){
        if(!keys(args,{"category","function"})||(args.get("category")&&!category)||(args.get("function")&&!function)||(category&&function))
            return errorResult("use either category or function string");
        if((category&&(category->empty()||category->size()>128||category->find('/')!=std::string::npos||category->find('\\')!=std::string::npos||category->find("..")!=std::string::npos))||
            (function&&(function->empty()||function->size()>128)))return errorResult("invalid documentation selector");
    }else if(!keys(args,{"query"})||!query||query->empty()||query->size()>128)return errorResult("query must be 1..128 bytes");
    std::string docsDirectory;
    {
        std::lock_guard<std::mutex> manager(managerMutex_);
        docsDirectory=docsDirectory_;
    }
    std::string error;Fd directory(openDocs(docsDirectory,error));if(directory.get()<0)return errorResult(error);
    if(name=="api_docs"){
        std::string text;if(!readDoc(directory.get(),"Lua-API.md",text,error))return errorResult(error);
        const auto headings=docHeadings(text);return apiSection(text,headings,category,function);
    }
    const int streamFd=openat(directory.get(),".",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    DIR* listing=streamFd<0?nullptr:fdopendir(streamFd);
    if(!listing){if(streamFd>=0)close(streamFd);return errorResult("cannot read packaged docs index");}
    std::vector<std::string> names;
    for(;;){
        errno=0;const auto* item=readdir(listing);
        if(!item){const bool failed=errno!=0;closedir(listing);if(failed)return errorResult("cannot enumerate packaged docs");break;}
        if(!docName(item->d_name))continue;
        if(names.size()>=64){closedir(listing);return errorResult("packaged docs exceed index bound");}
        names.emplace_back(item->d_name);
    }
    std::sort(names.begin(),names.end());
    const auto needle=folded(*query);const auto tokens=queryWords(needle);if(tokens.empty()||tokens.size()>16)return errorResult("query requires 1..16 searchable words");
    struct Hit{unsigned score;std::string file,snippet;};std::vector<Hit> hits;
    size_t total=0;
    for(const auto& file:names){
        std::string text;if(!readDoc(directory.get(),file,text,error))return errorResult(error);
        total+=text.size();if(total>(8u<<20))return errorResult("packaged docs exceed search bound");
        const auto lower=folded(text);unsigned score=0;size_t first=lower.size();
        if(const size_t p=lower.find(needle);p!=std::string::npos){score+=100;first=p;}
        const auto title=folded(file);for(const auto& token:tokens){
            if(title.find(token)!=std::string::npos)score+=20;
            if(const size_t p=lower.find(token);p!=std::string::npos){score+=10;first=std::min(first,p);continue;}
            if(token.size()<4||token.size()>64)continue;
            size_t p=0;while(p<lower.size()){
                while(p<lower.size()&&!((lower[p]>='a'&&lower[p]<='z')||(lower[p]>='0'&&lower[p]<='9')))++p;
                const size_t start=p;while(p<lower.size()&&((lower[p]>='a'&&lower[p]<='z')||(lower[p]>='0'&&lower[p]<='9')))++p;
                if(p>start&&nearWord(token,std::string_view(lower).substr(start,p-start))){score+=3;first=std::min(first,start);break;}
            }
        }
        if(!score)continue;const size_t begin=first<text.size()?(first>120?first-120:0):0;
        hits.push_back({score,file,displayText(std::string_view(text).substr(begin),1200)});
    }
    std::sort(hits.begin(),hits.end(),[](const Hit& a,const Hit& b){return a.score!=b.score?a.score>b.score:a.file<b.file;});
    Json results=Json::list();for(size_t i=0;i<std::min<size_t>(hits.size(),12);++i)results.array.push_back(Json::dict({
        {"category",Json::string(hits[i].file.substr(0,hits[i].file.size()-3))},{"score",Json::integer(hits[i].score)},{"snippet",Json::string(hits[i].snippet)}}));
    return mcp::toolResult(Json::dict({{"results",std::move(results)}}));
}
}
