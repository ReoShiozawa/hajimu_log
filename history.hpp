#pragma once
#include "bridge.hpp"
#include <set>

namespace history {
constexpr size_t maxScan=16*1024*1024;
constexpr size_t maxLine=1024*1024;
constexpr size_t maxNodes=100000;

// 一括記録した行を同じ上限で読み戻せるよう、マスク後の値を数える。
inline void checkNodes(const Json& value,size_t& remaining){
    if(!remaining) throw runtime_error("ログ1件の値が多すぎます");
    --remaining;
    if(value.is_structured()) for(auto& child:value) checkNodes(child,remaining);
}

// 末尾からブロック単位で読み、必要件数に達したら古い行は解析しない。
template<class Read,class Visit>
bool scan(uint64_t size,size_t& remaining,Read readBlock,Visit visit){
    char buffer[16384];
    string line;
    auto end=size;
    while(end){
        check(remaining>0,"ログの走査上限16 MiBを超えました");
        size_t n=size_t(min<uint64_t>(end,min(remaining,sizeof(buffer))));
        end-=n;
        remaining-=n;
        readBlock(end,buffer,n);
        for(size_t i=n;i>0;--i){
            char c=buffer[i-1];
            if(c=='\n'){
                if(end+i==size) continue;
                reverse(line.begin(),line.end());
                if(visit(line)) return true;
                line.clear();
            }else{
                if(line.size()==maxLine) throw runtime_error("ログ1行が1 MiBを超えました");
                line+=c;
            }
        }
    }
    if(!size) return false;
    reverse(line.begin(),line.end());
    return visit(line);
}

// 変換前に深さ・要素数・重複キーを制限し、解析エラーに行の内容を含めない。
inline Json parse(const string& line,size_t& nodes){
    using Event=Json::parse_event_t;
    vector<set<string>> keys;
    auto validate=[&](int depth,Event event,Json& value){
        if(depth>65) throw runtime_error("ログの入れ子が深すぎます");
        if(event==Event::object_start || event==Event::array_start || event==Event::value){
            if(++nodes>maxNodes) throw runtime_error("ログ1件の値が多すぎます");
        }
        if(event==Event::object_start) keys.emplace_back();
        if(event==Event::object_end) keys.pop_back();
        if(event==Event::key || (event==Event::value && value.is_string())){
            auto& s=value.get_ref<const string&>();
            if(s.find('\0')!=string::npos) throw runtime_error("ログにNULは使えません");
            if(event==Event::key && !keys.back().insert(s).second)
                throw runtime_error("ログのキーが重複しています");
        }
        if(event==Event::value && value.is_number_integer() && abs(value.get<double>())>9007199254740991.)
            throw runtime_error("ログの整数が範囲外です");
        return true;
    };
    check(line.find('\0')==string::npos,"ログにNULは使えません");
    try{
        auto row=Json::parse(line,validate);
        check(row.is_object() && row.size()==4 && row.at("timestamp").is_string() &&
              row.at("level").is_string() && row.at("message").is_string() &&
              row.at("fields").is_object(),"ログの形式が不正です");
        return row;
    }catch(const Json::exception&){
        throw runtime_error("ログのJSONまたは形式が不正です");
    }
}

// 辞書は指定項目だけ、配列やスカラーは値全体を照合する。
inline bool matches(const Json& data,const Json& filter){
    if(!filter.is_object()) return data==filter;
    if(!data.is_object()) return false;
    for(auto& [key,expected]:filter.items()){
        auto found=data.find(key);
        if(found==data.end() || !matches(*found,expected)) return false;
    }
    return true;
}

// 固定幅の UTC 表記だけを受理し、タイムゾーンや時刻型の幅に依存せず比較する。
inline void checkTime(const string& s){
    constexpr auto error="日時は実在する UTC の YYYY-MM-DDTHH:mm:ss.SSSZ で指定してください";
    if(s.size()!=24 || s[4]!='-' || s[7]!='-' || s[10]!='T' || s[13]!=':' ||
       s[16]!=':' || s[19]!='.' || s[23]!='Z') throw runtime_error(error);
    auto digits=[&](int pos,int n){
        int value=0;
        for(int i=pos;i<pos+n;i++){
            if(s[i]<'0' || s[i]>'9') throw runtime_error(error);
            value=value*10+(s[i]-'0');
        }
        return value;
    };
    int year=digits(0,4),month=digits(5,2),day=digits(8,2);
    bool leap=year%4==0 && (year%100!=0 || year%400==0);
    constexpr int days[]={0,31,28,31,30,31,30,31,31,30,31,30,31};
    if(!year || !month || month>12 || !day || day>days[month]+(month==2 && leap) ||
       digits(11,2)>23 || digits(14,2)>59 || digits(17,2)>59) throw runtime_error(error);
    digits(20,3);
}

inline Json fieldPath(const Value& steps){
    int n=len(steps);
    check(n>=1 && n<=64,"集計パスは1～64段です");
    Json path=Json::array();
    for(int i=0;i<n;i++){
        auto& step=at(steps,i);
        if(step.type==VALUE_STRING) path.push_back(str(step));
        else path.push_back(integer(step));
    }
    return path;
}
inline const Json* pick(const Json& data,const Json& path){
    const Json* value=&data;
    for(auto& step:path){
        if(step.is_string()){
            auto found=value->find(step.get_ref<const string&>());
            if(found==value->end()) return nullptr;
            value=&*found;
        }else{
            size_t index=step.get<size_t>();
            if(!value->is_array() || index>=value->size()) return nullptr;
            value=&(*value)[index];
        }
    }
    return value;
}

struct Statistics {
    size_t count=0,missing=0,nonNumeric=0;
    double lowest=0,highest=0,sum=0,correction=0;
    void add(const Json* value){
        if(!value){++missing;return;}
        if(!value->is_number()){++nonNumeric;return;}
        double x=value->get<double>();
        lowest=count?min(lowest,x):x;
        highest=count?max(highest,x):x;
        // 桁の異なる値を加算した際の丸め誤差を補正する。
        double next=sum+x;
        if(!isfinite(next)) throw runtime_error("合計が数値の範囲外です");
        correction+=abs(sum)>=abs(x)?(sum-next)+x:(x-next)+sum;
        sum=next;
        ++count;
    }
    Json finish() const {
        double total=sum+correction;
        check(isfinite(total),"合計が数値の範囲外です");
        return {{"count",count},{"missing",missing},{"non_numeric",nonNumeric},{"sum",total},
                {"min",count?Json(lowest):Json(nullptr)},{"max",count?Json(highest):Json(nullptr)},
                {"mean",count?Json(total/count):Json(nullptr)}};
    }
};

struct Groups {
    size_t missing=0,nonScalar=0;
    map<Json,size_t> counts;
    void add(const Json* value){
        if(!value){++missing;return;}
        if(value->is_structured()){++nonScalar;return;}
        ++counts[*value];
        if(counts.size()>1024) throw runtime_error("分類は1024種類までです");
    }
    Json finish() const {
        Json groups=Json::array();
        for(auto& [value,count]:counts) groups.push_back({{"value",value},{"count",count}});
        stable_sort(groups.begin(),groups.end(),[](const Json& a,const Json& b){
            return a.at("count")>b.at("count");
        });
        return {{"groups",std::move(groups)},{"missing",missing},{"non_scalar",nonScalar}};
    }
};

inline size_t timePrefix(const string& unit){
    if(unit=="second" || unit=="秒") return 19;
    if(unit=="minute" || unit=="分") return 16;
    if(unit=="hour" || unit=="時") return 13;
    if(unit=="day" || unit=="日") return 10;
    throw runtime_error("時間単位は秒・分・時・日のいずれかです");
}
inline string bucketStart(const string& stamp,size_t prefix){
    static const string zero="0000-00-00T00:00:00.000Z";
    return stamp.substr(0,prefix)+zero.substr(prefix);
}

// 端点を含む線形補間。異符号の差が倍精度の範囲を超える場合も処理する。
inline double percentile(const vector<double>& sorted,double percent){
    double pos=(percent/100.)*(sorted.size()-1);
    size_t left=size_t(pos);
    double t=pos-left;
    if(!t) return sorted[left];
    double x=sorted[left],y=sorted[left+1];
    return x<0 && y>0?(1-t)*x+t*y:x+(y-x)*t;
}
}
