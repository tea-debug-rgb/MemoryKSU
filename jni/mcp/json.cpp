#include "json.h"

#include <utility>

namespace memk::mcp {
Json Json::null() { return {}; }
Json Json::booleanValue(bool value) { Json j; j.kind=Kind::Boolean; j.boolean=value; return j; }
Json Json::number(std::string value) { Json j; j.kind=Kind::Number; j.text=std::move(value); return j; }
Json Json::integer(int64_t value) { return number(std::to_string(value)); }
Json Json::string(std::string value) { Json j; j.kind=Kind::String; j.text=std::move(value); return j; }
Json Json::list(std::vector<Json> value) { Json j; j.kind=Kind::Array; j.array=std::move(value); return j; }
Json Json::dict(std::map<std::string,Json> value) { Json j; j.kind=Kind::Object; j.object=std::move(value); return j; }
const Json* Json::get(std::string_view key) const {
    if (kind!=Kind::Object) return nullptr;
    // The fixed public map type has no heterogeneous comparator.
    auto it=object.find(std::string(key)); return it==object.end()?nullptr:&it->second;
}
namespace {
// Persistent review documents can exceed the HTTP request limit; HTTP enforces
// its independent 1 MiB cap before invoking this shared parser.
constexpr size_t kMaxBytes=2*1024*1024, kMaxNodes=65536, kMaxDepth=64;
void utf8(std::string& out, unsigned cp) {
    if(cp<0x80) out.push_back(static_cast<char>(cp));
    else if(cp<0x800) { out.push_back(static_cast<char>(0xc0|(cp>>6))); out.push_back(static_cast<char>(0x80|(cp&63))); }
    else if(cp<0x10000) { out.push_back(static_cast<char>(0xe0|(cp>>12))); out.push_back(static_cast<char>(0x80|((cp>>6)&63))); out.push_back(static_cast<char>(0x80|(cp&63))); }
    else { out.push_back(static_cast<char>(0xf0|(cp>>18))); out.push_back(static_cast<char>(0x80|((cp>>12)&63))); out.push_back(static_cast<char>(0x80|((cp>>6)&63))); out.push_back(static_cast<char>(0x80|(cp&63))); }
}
struct Parser {
    std::string_view in; size_t pos=0, nodes=0;
    void ws() { while(pos<in.size() && (in[pos]==' '||in[pos]=='\t'||in[pos]=='\r'||in[pos]=='\n')) ++pos; }
    bool take(char c) { if(pos<in.size()&&in[pos]==c) { ++pos; return true; } return false; }
    bool hex(unsigned& v) {
        if(in.size()-pos<4) return false;
        v=0; for(int i=0;i<4;++i) { unsigned char c=in[pos++]; unsigned n;
            if(c>='0'&&c<='9') n=c-'0'; else if(c>='a'&&c<='f') n=c-'a'+10; else if(c>='A'&&c<='F') n=c-'A'+10; else return false;
            v=(v<<4)|n;
        } return true;
    }
    bool str(std::string& out) {
        if(!take('"')) return false;
        while(pos<in.size()) {
            unsigned char c=in[pos++];
            if(c=='"') return true;
            if(c<32) return false;
            if(c=='\\') {
                if(pos==in.size()) return false;
                switch(in[pos++]) {
                case '"': out+='"'; break; case '\\': out+='\\'; break; case '/': out+='/'; break;
                case 'b': out+='\b'; break; case 'f': out+='\f'; break; case 'n': out+='\n'; break; case 'r': out+='\r'; break; case 't': out+='\t'; break;
                case 'u': { unsigned cp; if(!hex(cp)) return false;
                    if(cp>=0xd800&&cp<=0xdbff) { unsigned lo; if(!take('\\')||!take('u')||!hex(lo)||lo<0xdc00||lo>0xdfff) return false; cp=0x10000+((cp-0xd800)<<10)+(lo-0xdc00); }
                    else if(cp>=0xdc00&&cp<=0xdfff) return false;
                    utf8(out,cp); break;
                }
                default: return false;
                }
            } else if(c<0x80) out.push_back(static_cast<char>(c));
            else {
                unsigned cp; int n; unsigned min;
                if(c>=0xc2&&c<=0xdf) {cp=c&31;n=1;min=0x80;} else if(c>=0xe0&&c<=0xef) {cp=c&15;n=2;min=0x800;} else if(c>=0xf0&&c<=0xf4) {cp=c&7;n=3;min=0x10000;} else return false;
                size_t start=pos-1;
                for(int i=0;i<n;++i) { if(pos==in.size()) return false; unsigned char d=in[pos++]; if((d&0xc0)!=0x80) return false; cp=(cp<<6)|(d&63); }
                if(cp<min||cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff)) return false;
                out.append(in.substr(start,n+1));
            }
        } return false;
    }
    bool value(Json& out,size_t depth) {
        if(depth>kMaxDepth||++nodes>kMaxNodes) return false;
        ws(); if(pos==in.size()) return false;
        if(in[pos]=='"') { out.kind=Json::Kind::String; return str(out.text); }
        if(take('{')) {
            out.kind=Json::Kind::Object; ws(); if(take('}')) return true;
            do { ws(); std::string key; Json child; if(!str(key)) return false; ws(); if(!take(':')||!value(child,depth+1)) return false;
                if(!out.object.emplace(std::move(key),std::move(child)).second) return false;
                ws(); if(take('}')) return true;
            } while(take(',')); return false;
        }
        if(take('[')) {
            out.kind=Json::Kind::Array; ws(); if(take(']')) return true;
            do { Json child; if(!value(child,depth+1)) return false; out.array.push_back(std::move(child)); ws(); if(take(']')) return true; } while(take(',')); return false;
        }
        for(auto literal:{std::string_view("true"),std::string_view("false"),std::string_view("null")}) {
            if(in.substr(pos,literal.size())==literal) {pos+=literal.size(); if(literal!="null") {out.kind=Json::Kind::Boolean;out.boolean=literal=="true";} return true;}
        }
        size_t start=pos; take('-');
        if(!take('0')) { if(pos==in.size()||in[pos]<'1'||in[pos]>'9') return false; do {++pos;} while(pos<in.size()&&in[pos]>='0'&&in[pos]<='9'); }
        if(take('.')) { size_t begin=pos; while(pos<in.size()&&in[pos]>='0'&&in[pos]<='9') ++pos; if(begin==pos) return false; }
        if(take('e')||take('E')) { if(!take('+')) take('-'); size_t begin=pos; while(pos<in.size()&&in[pos]>='0'&&in[pos]<='9') ++pos; if(begin==pos) return false; }
        out=Json::number(std::string(in.substr(start,pos-start))); return true;
    }
};
void quote(std::string& out,std::string_view text) {
    static constexpr char hex[]="0123456789abcdef";
    out+='"'; for(unsigned char c:text) { switch(c) {
    case '"': out+="\\\""; break; case '\\':out+="\\\\";break; case '\b':out+="\\b";break;case '\f':out+="\\f";break;case '\n':out+="\\n";break;case '\r':out+="\\r";break;case '\t':out+="\\t";break;
    default: if(c<32) {out+="\\u00";out+=hex[c>>4];out+=hex[c&15];} else out.push_back(static_cast<char>(c));
    }} out+='"';
}
void dump(std::string& out,const Json& j) {
    switch(j.kind) {
    case Json::Kind::Null:out+="null";break;case Json::Kind::Boolean:out+=j.boolean?"true":"false";break;case Json::Kind::Number:out+=j.text;break;case Json::Kind::String:quote(out,j.text);break;
    case Json::Kind::Array: {out+='[';bool first=true;for(const auto& v:j.array) {if(!first) out+=',';first=false;dump(out,v);}out+=']';break;}
    case Json::Kind::Object: {out+='{';bool first=true;for(const auto& [key,v]:j.object) {if(!first) out+=',';first=false;quote(out,key);out+=':';dump(out,v);}out+='}';break;}
    }
}
}
bool parseJson(std::string_view input,Json& value,std::string& error) {
    error.clear(); if(input.size()>kMaxBytes) {error="JSON exceeds byte limit";return false;}
    Parser p{input};Json parsed;
    if(!p.value(parsed,0)) {error="Invalid JSON or JSON complexity limit exceeded";return false;}
    p.ws();if(p.pos!=input.size()) {error="Trailing JSON data";return false;} value=std::move(parsed);return true;
}
std::string Json::dump() const {std::string out; ::memk::mcp::dump(out,*this);return out;}
} // namespace memk::mcp
