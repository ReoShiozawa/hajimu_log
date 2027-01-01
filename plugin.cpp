#include <fcntl.h>
#ifndef _WIN32
#include <sys/file.h>
#endif
#include "bridge.hpp"
#include "history.hpp"
#include "output.hpp"
#include <chrono>
#include <mutex>
#include <set>
#include <sys/stat.h>

namespace {
const vector<string> levels={"trace","debug","info","warn","error","fatal","off"};
const vector<string> labels={"追跡","デバッグ","情報","警告","エラー","致命","無効"};
int level(string s,bool allowOff=true){
    for(char& c:s) if(c>='A' && c<='Z') c+=32;
    if(s=="warning") s="warn";
    for(size_t i=0;i<levels.size()-(allowOff?0:1);i++)
        if(s==levels[i] || s==labels[i]) return int(i);
    throw runtime_error("不明なレベルです");
}

string timestamp(){
    using namespace chrono;
    auto now=system_clock::now();
    auto secondsPart=floor<seconds>(now);
    auto raw=system_clock::to_time_t(secondsPart);
    tm utc{};
#ifdef _WIN32
    check(gmtime_s(&utc,&raw)==0,"日時変換失敗");
#else
    check(gmtime_r(&raw,&utc)!=nullptr,"日時変換失敗");
#endif
    ostringstream out;
    out<<put_time(&utc,"%Y-%m-%dT%H:%M:%S")<<'.'<<setfill('0')<<setw(3)
       <<duration_cast<milliseconds>(now-secondsPart).count()<<'Z';
    return out.str();
}

// Existing generations must be regular files, never links or directories.
#ifdef _WIN32
class NativeFile {
public:
    HANDLE handle;
    DWORD error;
    NativeFile(const string& path,DWORD access,DWORD mode,DWORD share=FILE_SHARE_READ|FILE_SHARE_WRITE){
        auto native=fs::u8path(path);
        handle=CreateFileW(native.c_str(),access,share,nullptr,mode,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        error=GetLastError();
    }
    NativeFile(const NativeFile&)=delete;
    ~NativeFile(){if(handle!=INVALID_HANDLE_VALUE) CloseHandle(handle);}
    void validate() const {
        BY_HANDLE_FILE_INFORMATION info{};
        check(handle!=INVALID_HANDLE_VALUE && GetFileType(handle)==FILE_TYPE_DISK &&
              GetFileInformationByHandle(handle,&info) && info.nNumberOfLinks==1 &&
              !(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)),
              "専用の通常ファイルが必要です");
    }
};
bool regular(const string& path){
    NativeFile file(path,FILE_READ_ATTRIBUTES,OPEN_EXISTING);
    if(file.handle==INVALID_HANDLE_VALUE && file.error==ERROR_FILE_NOT_FOUND) return false;
    file.validate();
    return true;
}
class FileLock {
    NativeFile file;
    OVERLAPPED range{};
public:
    explicit FileLock(const string& path):file(path+".lock",GENERIC_READ|GENERIC_WRITE,OPEN_ALWAYS){
        file.validate();
        check(LockFileEx(file.handle,LOCKFILE_EXCLUSIVE_LOCK,0,1,0,&range),"ログ排他失敗");
    }
    ~FileLock(){UnlockFileEx(file.handle,0,1,0,&range);}
};
static void appendNative(const string& path,const string& line){
    NativeFile file(path,GENERIC_WRITE|FILE_READ_ATTRIBUTES,OPEN_ALWAYS,FILE_SHARE_READ);
    file.validate();
    LARGE_INTEGER zero{},start{};
    check(SetFilePointerEx(file.handle,zero,&start,FILE_END),"末尾への移動失敗");
    for(size_t pos=0;pos<line.size();){
        DWORD count=0;
        if(!WriteFile(file.handle,line.data()+pos,DWORD(min(line.size()-pos,size_t(1048576))),
                      &count,nullptr) || !count){
            if(SetFilePointerEx(file.handle,start,nullptr,FILE_BEGIN)) SetEndOfFile(file.handle);
            throw runtime_error("ログ書き込み失敗");
        }
        pos+=count;
    }
}
#else
bool regular(const string& path){
    struct stat st{};
    if(lstat(path.c_str(),&st)==0){
        check(S_ISREG(st.st_mode) && st.st_nlink==1,"専用の通常ファイルが必要です");
        return true;
    }
    check(errno==ENOENT,"ファイル確認失敗");
    return false;
}

// The log itself is renamed during rotation. Keep the lock inode stable.
class FileLock {
    int fd;
public:
    explicit FileLock(const string& path){
        string name=path+".lock";
        regular(name);
        fd=::open(name.c_str(),O_CREAT|O_RDWR|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK,0600);
        check(fd>=0,"ログロックを開けません");
        struct stat st{};
        if(!fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_nlink==1){
            while(flock(fd,LOCK_EX)!=0){
                if(errno==EINTR) continue;
                ::close(fd);
                throw runtime_error("ログ排他失敗");
            }
            struct stat current{};
            if(!lstat(name.c_str(),&current) && current.st_dev==st.st_dev &&
               current.st_ino==st.st_ino && current.st_nlink==1) return;
        }
        ::close(fd);
        throw runtime_error("ロックには専用の通常ファイルが必要です");
    }
    FileLock(const FileLock&)=delete;
    ~FileLock(){::close(fd);}
};
#endif

// 名前の検査に加え、実際に開いた対象も単一リンクの通常ファイルに限定する。
template<class Visit>
bool scanFile(const string& path,size_t& remaining,Visit visit){
    if(!regular(path)) return false;
#ifdef _WIN32
    NativeFile file(path,GENERIC_READ,OPEN_EXISTING,FILE_SHARE_READ);
    file.validate();
    LARGE_INTEGER size{};
    check(GetFileSizeEx(file.handle,&size) && size.QuadPart>=0,"ログサイズ取得失敗");
    auto readBlock=[&](uint64_t offset,char* buffer,size_t n){
        LARGE_INTEGER pos{};
        pos.QuadPart=LONGLONG(offset);
        DWORD count=0;
        check(SetFilePointerEx(file.handle,pos,nullptr,FILE_BEGIN) &&
              ReadFile(file.handle,buffer,DWORD(n),&count,nullptr) && count==n,"ログ読み込み失敗");
    };
    return history::scan(size.QuadPart,remaining,readBlock,visit);
#else
    int fd=::open(path.c_str(),O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    check(fd>=0,"ログを開けません");
    struct Close { int fd; ~Close(){::close(fd);} } guard{fd};
    struct stat st{};
    check(!fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_nlink==1 && st.st_size>=0,
          "専用の通常ファイルが必要です");
    auto readBlock=[&](uint64_t offset,char* buffer,size_t n){
        for(size_t done=0;done<n;){
            auto count=::pread(fd,buffer+done,n-done,off_t(offset+done));
            if(count<0 && errno==EINTR) continue;
            check(count>0,"ログ読み込み失敗");
            done+=size_t(count);
        }
    };
    return history::scan(st.st_size,remaining,readBlock,visit);
#endif
}

string foldKey(string s){
    for(auto& c:s) if(c>='A' && c<='Z') c+=32;
    return s;
}
struct MaskPath {
    bool hide=false;
    map<string,MaskPath> children;
};
struct LogView {
    string path;
    int keep=3;
    set<string> hidden;
    MaskPath paths;
    void mask(Json& data,const MaskPath* path) const {
        if(hidden.empty() && (!path || path->children.empty())) return;
        if(data.is_array()){
            // 配列はパスを消費せず、全要素に同じ規則を適用する。
            for(auto& item:data) mask(item,path);
        }else if(data.is_object()){
            for(auto& [key,value]:data.items()){
                auto name=foldKey(key);
                const MaskPath* child=nullptr;
                if(path){
                    auto it=path->children.find(name);
                    if(it!=path->children.end()) child=&it->second;
                }
                if(hidden.count(name) || (child && child->hide)) value="[REDACTED]";
                else mask(value,child);
            }
        }
    }
    bool console() const {return path=="stdout" || path=="stderr";}
    string generation(int i) const {return i?path+"."+to_string(i):path;}
};
struct Logger : LogView {
    int threshold=2,limit=0;
    Json context=Json::object();
    bool rotateLocked() const {
        if(!regular(path) || fs::file_size(fs::u8path(path))==0) return false;
        for(int i=1;i<=keep;i++) regular(generation(i));
        for(int i=keep;i>0;i--){
            string src=generation(i-1);
            if(regular(src)) fs::rename(fs::u8path(src),fs::u8path(generation(i)));
        }
        return true;
    }
    void append(const string& line) const {
        if(console()){
            FILE* f=path=="stdout"?stdout:stderr;
            check(fwrite(line.data(),1,line.size(),f)==line.size() && !fflush(f),"出力失敗");
            return;
        }
        FileLock lock(path);
        appendLocked(line);
    }
    void appendLocked(const string& line) const {
        if(regular(path) && limit){
            auto size=fs::file_size(fs::u8path(path));
            if(size && size+line.size()>size_t(limit)){
                // Do not discard the oldest generation if staging fails (e.g. disk full).
                Output next(path);
                next.append(line.data(),line.size());
                next.prepare();
                rotateLocked();
                next.finish(false);
                return;
            }
        }
#ifdef _WIN32
        appendNative(path,line);
#else
        int fd=::open(path.c_str(),O_WRONLY|O_APPEND|O_CREAT|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC,0600);
        check(fd>=0,"ログを開けません");
        struct stat st{};
        if(fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_nlink!=1){
            ::close(fd);
            throw runtime_error("専用の通常ファイルが必要です");
        }
        size_t pos=0;
        while(pos<line.size()){
            auto n=::write(fd,line.data()+pos,line.size()-pos);
            if(n<0 && errno==EINTR) continue;
            if(n<=0) break;
            pos+=n;
        }
        if(pos && pos<line.size()){
            struct stat after{};
            if(!fstat(fd,&after) && after.st_size==st.st_size+off_t(pos))
                (void)ftruncate(fd,st.st_size);
        }
        check(::close(fd)==0 && pos==line.size(),"ログ書き込み失敗");
#endif
    }
};
Handles<Logger> logs;
mutex gate;

Value create(int,Args a){
    lock_guard<mutex> lock(gate);
    Logger l;
    l.path=str(a[0]);
    l.threshold=level(str(a[1]));
    check(!l.path.empty(),"保存先が空です");
    if(!l.console()){
        l.path=fs::absolute(fs::u8path(l.path)).u8string();
        FileLock fileLock(l.path);
        if(!regular(l.path)){
            Output out(l.path);
            out.finish(false);
        }
#ifdef _WIN32
        NativeFile(l.path,GENERIC_WRITE|FILE_READ_ATTRIBUTES,OPEN_EXISTING).validate();
#else
        check(!access(l.path.c_str(),W_OK),"書き込みできません");
#endif
    }
    return logs.add(std::move(l));
}
Value dispose(int,Args a){
    lock_guard<mutex> lock(gate);
    return logs.close(a[0]);
}
Value rotation(int,Args a){
    lock_guard<mutex> lock(gate);
    auto& l=logs.get(a[0]);
    check(!l.console(),"ファイル専用です");
    int limit=integer(a[1]),keep=integer(a[2],1,100);
    l.limit=limit;
    l.keep=keep;
    return hajimu_bool(true);
}
Value rotateNow(int,Args a){
    lock_guard<mutex> lock(gate);
    auto& l=logs.get(a[0]);
    check(!l.console(),"コンソールは回転できません");
    FileLock fileLock(l.path);
    return hajimu_bool(l.rotateLocked());
}
Value threshold(int,Args a){
    lock_guard<mutex> lock(gate);
    logs.get(a[0]).threshold=level(str(a[1]));
    return hajimu_bool(true);
}
Value enabled(int,Args a){
    lock_guard<mutex> lock(gate);
    return hajimu_bool(level(str(a[1]),false)>=logs.get(a[0]).threshold);
}
Json fields(const Value& v){
    check(v.type==VALUE_DICT,"項目は辞書で指定してください");
    return convert(v);
}
struct Selection {
    int minimum=0;
    Json filter=Json::object();
    string from,until;
    bool timed=false;
};
Selection selection(const Value& options){
    check(options.type==VALUE_DICT,"検索条件には辞書が必要です");
    Selection s;
    s.timed=true;
    auto& d=options.dict;
    for(int i=0;i<d.length;i++){
        string key=d.keys[i];
        auto& v=d.values[i];
        if(key=="min_level") s.minimum=level(str(v),false);
        else if(key=="fields") s.filter=fields(v);
        else if(key=="from" || key=="until"){
            auto& bound=key=="from"?s.from:s.until;
            bound=str(v);
            history::checkTime(bound);
        }else throw runtime_error("未対応の検索条件です");
    }
    check(s.from.empty() || s.until.empty() || s.from<s.until,"開始は終了より前にしてください");
    return s;
}

LogView snapshot(const Value& handle){
    lock_guard<mutex> lock(gate);
    auto& logger=logs.get(handle);
    check(!logger.console(),"ファイル専用です");
    return logger;
}
// 時刻順とは限らないので、期間外の行でも世代の走査は打ち切らない。
template<class Visit>
void visitHistory(const Value& handle,const Selection& s,Visit accept){
    // 共通項目は複製せず、走査中は別のログのハンドル操作を止めない。
    auto l=snapshot(handle);
    FileLock fileLock(l.path);
    size_t remaining=history::maxScan;
    auto visit=[&](const string& line){
        size_t nodes=0;
        auto row=history::parse(line,nodes);
        int severity=level(row.at("level").get<string>(),false);
        if(s.timed){
            auto& stamp=row.at("timestamp").get_ref<const string&>();
            history::checkTime(stamp);
            if(stamp<s.from || (!s.until.empty() && stamp>=s.until)) return false;
        }
        if(severity<s.minimum) return false;
        // 照合・集計の両方に現在のマスクを適用する。
        auto& data=row.at("fields");
        l.mask(data,&l.paths);
        return history::matches(data,s.filter) && accept(row,severity,nodes);
    };
    for(int i=0;i<=l.keep;i++){
        if(scanFile(l.generation(i),remaining,visit)) break;
    }
}
Value readHistory(int n,Args a){
    Selection s;
    if(n==3) s=selection(a[1]);
    if(n==4){
        s.minimum=level(str(a[1]),false);
        s.filter=fields(a[2]);
    }
    size_t count=integer(a[n-1],1,1000),available=history::maxNodes;
    Json rows=Json::array();
    visitHistory(a[0],s,[&](Json& row,int,size_t nodes){
        check(nodes<=available,"検索結果の値が多すぎます");
        available-=nodes;
        rows.push_back(std::move(row));
        return rows.size()==count;
    });
    reverse(rows.begin(),rows.end());
    return toValue(rows);
}
struct LevelCounts {
    size_t total=0;
    vector<size_t> counts=vector<size_t>(levels.size()-1);
    void add(int severity){++total;++counts[severity];}
    void attach(Json& row) const {
        row["total"]=total;
        for(size_t i=0;i<counts.size();i++) row["levels"][levels[i]]=counts[i];
    }
};
template<class Collector>
Value aggregate(int,Args a){
    auto s=selection(a[1]);
    auto path=history::fieldPath(a[2]);
    Collector collector;
    LevelCounts counts;
    visitHistory(a[0],s,[&](const Json& row,int severity,size_t){
        counts.add(severity);
        collector.add(history::pick(row.at("fields"),path));
        return false;
    });
    auto summary=collector.finish();
    counts.attach(summary);
    return toValue(summary);
}
struct Bucket {
    LevelCounts levels;
    history::Statistics stats;
};

template<bool timed>
Value groupedStats(int,Args a){
    auto s=selection(a[1]);
    auto metric=history::fieldPath(a[2]);
    size_t prefix=0;
    Json groupPath;
    if(timed) prefix=history::timePrefix(str(a[3]));
    else groupPath=history::fieldPath(a[3]);
    map<Json,Bucket> buckets;
    LevelCounts all;
    size_t missing=0,nonScalar=0;
    visitHistory(a[0],s,[&](const Json& row,int severity,size_t){
        all.add(severity);
        auto& data=row.at("fields");
        Json key;
        if(timed){
            key=history::bucketStart(row.at("timestamp").get_ref<const string&>(),prefix);
        }else{
            auto group=history::pick(data,groupPath);
            if(!group){++missing;return false;}
            if(group->is_structured()){++nonScalar;return false;}
            key=*group;
        }
        auto& bucket=buckets[key];
        if(buckets.size()>1024) throw runtime_error("集計区分は1024種類までです");
        bucket.levels.add(severity);
        bucket.stats.add(history::pick(data,metric));
        return false;
    });
    Json summary=Json::object(),rows=Json::array();
    all.attach(summary);
    for(auto& [key,bucket]:buckets){
        auto item=bucket.stats.finish();
        bucket.levels.attach(item);
        item[timed?"start":"value"]=key;
        rows.push_back(std::move(item));
    }
    if(!timed){
        summary["missing_group"]=missing;
        summary["non_scalar_group"]=nonScalar;
    }
    summary[timed?"buckets":"groups"]=std::move(rows);
    return toValue(summary);
}

template<bool quantiles>
Value distribution(int,Args a){
    auto s=selection(a[1]);
    auto path=history::fieldPath(a[2]);
    int n=len(a[3]);
    check(n>0 && n<=256,"集計点は1～256件必要です");
    vector<double> points;
    for(int i=0;i<n;i++){
        double x=num(at(a[3],i));
        if(quantiles) check(x>=0 && x<=100,"百分位は0～100で指定してください");
        else check(points.empty() || x>points.back(),"境界値は重複のない昇順で指定してください");
        points.push_back(x);
    }
    LevelCounts all;
    vector<double> samples;
    vector<size_t> bins(points.size()+1);
    size_t missing=0,nonNumeric=0;
    visitHistory(a[0],s,[&](const Json& row,int severity,size_t){
        all.add(severity);
        auto value=history::pick(row.at("fields"),path);
        if(!value) ++missing;
        else if(!value->is_number()) ++nonNumeric;
        else{
            double x=value->get<double>();
            if(quantiles) samples.push_back(x);
            else ++bins[lower_bound(points.begin(),points.end(),x)-points.begin()];
        }
        return false;
    });
    Json out={{"count",all.total-missing-nonNumeric},{"missing",missing},{"non_numeric",nonNumeric}};
    all.attach(out);
    if(quantiles){
        sort(samples.begin(),samples.end());
        out["percentiles"]=points;
        auto& values=out["values"];
        for(double p:points) values.push_back(samples.empty()?Json(nullptr):Json(history::percentile(samples,p)));
    }else{
        out["bounds"]=points;
        out["bins"]=bins;
    }
    return toValue(out);
}

Value inspectGenerations(int,Args a){
    auto l=snapshot(a[0]);
    Json files=Json::array();
    size_t remaining=history::maxScan;
    {
        FileLock fileLock(l.path);
        for(int i=0;i<=l.keep;i++){
            auto path=l.generation(i);
            if(!regular(path)) continue;
            LevelCounts counts;
            string earliest,latest;
            try{
                scanFile(path,remaining,[&](const string& line){
                    size_t nodes=0;
                    auto row=history::parse(line,nodes);
                    auto& stamp=row.at("timestamp").get_ref<const string&>();
                    history::checkTime(stamp);
                    if(earliest.empty() || stamp<earliest) earliest=stamp;
                    if(stamp>latest) latest=stamp;
                    counts.add(level(row.at("level").get<string>(),false));
                    return false;
                });
            }catch(const runtime_error& e){
                throw runtime_error("世代"+to_string(i)+": "+e.what());
            }
            Json file={{"generation",i},{"bytes",fs::file_size(fs::u8path(path))},
                       {"earliest",counts.total?Json(earliest):Json(nullptr)},
                       {"latest",counts.total?Json(latest):Json(nullptr)}};
            counts.attach(file);
            files.push_back(std::move(file));
        }
    }
    return toValue(files);
}
Value withContext(int,Args a){
    lock_guard<mutex> lock(gate);
    // 呼び出し時の設定を複製し、親の変更や終了から独立させる。
    Logger child=logs.get(a[0]);
    child.context.update(fields(a[1]));
    return logs.add(std::move(child));
}
Value context(int,Args a){
    lock_guard<mutex> lock(gate);
    logs.get(a[0]).context=fields(a[1]);
    return hajimu_bool(true);
}
Value redaction(int,Args a){
    lock_guard<mutex> lock(gate);
    auto& l=logs.get(a[0]);
    set<string> keys;
    int count=len(a[1]);
    check(count<=1024,"マスク項目は1024件までです");
    for(int i=0;i<count;i++){
        auto key=str(at(a[1],i));
        check(!key.empty(),"空のマスク項目は使えません");
        keys.insert(foldKey(key));
    }
    l.hidden.swap(keys);
    return hajimu_bool(true);
}
Value redactionPaths(int,Args a){
    lock_guard<mutex> lock(gate);
    auto& l=logs.get(a[0]);
    MaskPath paths;
    int count=len(a[1]);
    check(count<=1024,"マスクパスは1024件までです");
    for(int i=0;i<count;i++){
        auto& path=at(a[1],i);
        int depth=len(path);
        check(depth>=1 && depth<=64,"マスクパスは1～64段です");
        auto node=&paths;
        for(int j=0;j<depth;j++){
            auto name=str(at(path,j));
            check(!name.empty(),"空のマスク項目は使えません");
            node=&node->children[foldKey(name)];
        }
        node->hide=true;
    }
    // 全件が有効なときだけ交換する。
    l.paths=std::move(paths);
    return hajimu_bool(true);
}
Json makeEvent(const Logger& l,int severity,const Value& message,const Value* extra){
    Json data=l.context;
    if(extra) data.update(fields(*extra));
    l.mask(data,&l.paths);
    return {{"timestamp",timestamp()},{"level",levels[severity]},
            {"message",str(message)},{"fields",std::move(data)}};
}
Value writeBatch(int,Args a){
    lock_guard<mutex> lock(gate);
    auto& l=logs.get(a[0]);
    check(!l.console(),"一括記録はファイル専用です");
    int count=len(a[1]);
    check(count>=1 && count<=1000,"一括記録は1～1000件必要です");
    vector<string> lines;
    size_t remaining=history::maxScan;
    // 入力不正なら1行も追記しない。書き込み中の障害時は記録済みの行が残る。
    for(int i=0;i<count;i++){
        try{
            auto& entry=at(a[1],i);
            check(len(entry)==3,"レベル・本文・項目が必要です");
            int severity=level(str(at(entry,0)),false);
            if(severity<l.threshold){
                (void)str(at(entry,1));
                (void)fields(at(entry,2));
                continue;
            }
            auto event=makeEvent(l,severity,at(entry,1),&at(entry,2));
            size_t nodes=history::maxNodes;
            history::checkNodes(event,nodes);
            auto line=event.dump()+"\n";
            check(line.size()-1<=history::maxLine && line.size()<=remaining,"一括記録のサイズ上限です");
            remaining-=line.size();
            lines.push_back(std::move(line));
        }catch(const runtime_error& e){
            throw runtime_error("記録"+to_string(i+1)+": "+e.what());
        }
    }
    if(!lines.empty()){
        FileLock fileLock(l.path);
        for(auto& line:lines) l.appendLocked(line);
    }
    return hajimu_number(lines.size());
}
// 長い文書や認証情報が入る自由本文・共通項目を使わないジョブ監査。
Value recordJob(int,Args a){
    lock_guard<mutex> lock(gate);
    auto& l=logs.get(a[0]);
    auto kind=str(a[1]),status=str(a[2]),jobId=str(a[3]),fingerprint=str(a[4]),diagnostic=str(a[6]);
    static const set<string> kinds={"import","export","solve","render","save","load","revision","validate","backup"};
    static const map<string,int> severity={{"queued",2},{"running",2},{"success",2},{"failed",4},{"cancelled",3},{"rejected",3}};
    static const set<string> diagnostics={"none","input","validation","io","timeout","resource","unsupported","internal","conflict"};
    check(kinds.count(kind)&&severity.count(status)&&diagnostics.count(diagnostic),"監査種別・状態・診断コードが不正です");
    auto hex=[](const string& v,size_t n){return v.size()==n&&all_of(v.begin(),v.end(),[](char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');});};
    check(hex(jobId,32),"job_idは小文字16進32文字です");
    check(fingerprint.empty()||hex(fingerprint,64),"fingerprintは空または小文字16進64文字です");
    double elapsed=num(a[5]);check(elapsed>=0&&elapsed<=8640000000.0,"経過時間が範囲外");
    int rank=severity.at(status);
    if(rank<l.threshold)return hajimu_bool(false);
    Json data={{"job_id",jobId},{"kind",kind},{"status",status},{"fingerprint",fingerprint},{"elapsed_ms",elapsed},{"diagnostic",diagnostic}};
    l.mask(data,&l.paths);
    Json event={{"timestamp",timestamp()},{"level",levels[rank]},{"message","job_audit"},{"fields",std::move(data)}};
    l.append(event.dump()+"\n");return hajimu_bool(true);
}

// 調査用の相関IDのみ。ファイル名、命令、例外本文、認証情報の自由欄は設けない。
bool auditHex(const string& s,size_t n){
    return s.size()==n&&all_of(s.begin(),s.end(),[](char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');});
}
const set<string> operationKinds={"compile","worker","commit","recover","render","import","export","validate"};
const map<string,int> operationSeverity={{"queued",2},{"running",2},{"success",2},{"failed",4},{"cancelled",3},{"rejected",3}};
const set<string> operationDiagnostics={"none","input","validation","io","timeout","resource","unsupported","internal","conflict","stale_generation"};
bool validOperation(const Json& d){
    if(!d.is_object()||d.size()!=8) return false;
    for(auto key:{"trace_id","span_id","parent_span_id","kind","status","diagnostic"})
        if(!d.contains(key)||!d[key].is_string())return false;
    if(!d.contains("generation")||!d["generation"].is_number_integer()||
       !d.contains("elapsed_ms")||!d["elapsed_ms"].is_number())return false;
    const auto trace=d["trace_id"].get<string>(),span=d["span_id"].get<string>(),parent=d["parent_span_id"].get<string>();
    if(!auditHex(trace,32)||!auditHex(span,32)||(!parent.empty()&&(!auditHex(parent,32)||parent==span)))return false;
    double generation=d["generation"].get<double>(),elapsed=d["elapsed_ms"].get<double>();
    return generation>=0&&generation<=2147483647&&isfinite(elapsed)&&elapsed>=0&&elapsed<=8640000000.0&&
        operationKinds.count(d["kind"].get<string>())&&operationSeverity.count(d["status"].get<string>())&&
        operationDiagnostics.count(d["diagnostic"].get<string>());
}
Value recordOperation(int,Args a){
    lock_guard<mutex> lock(gate);
    auto& l=logs.get(a[0]);
    Json d={{"trace_id",str(a[1])},{"span_id",str(a[2])},{"parent_span_id",str(a[3])},
            {"generation",integer(a[4])},{"kind",str(a[5])},{"status",str(a[6])},
            {"elapsed_ms",num(a[7])},{"diagnostic",str(a[8])}};
    check(validOperation(d),"操作監査の固定項目が不正です");
    int rank=operationSeverity.at(d["status"].get<string>());
    if(rank<l.threshold)return hajimu_bool(false);
    l.mask(d,&l.paths);
    Json event={{"timestamp",timestamp()},{"level",levels[rank]},{"message","operation_audit"},{"fields",std::move(d)}};
    l.append(event.dump()+"\n");return hajimu_bool(true);
}
Value queryOperation(int,Args a){
    string trace=str(a[1]);check(auditHex(trace,32),"trace_idは小文字16進32文字です");
    size_t count=integer(a[2],1,1000);
    Selection s;s.timed=true;s.filter={{"trace_id",trace}};
    Json list=Json::array();
    visitHistory(a[0],s,[&](Json& row,int severity,size_t){
        if(row.at("message")!="operation_audit"||!validOperation(row.at("fields")))return false;
        if(severity!=operationSeverity.at(row["fields"]["status"].get<string>()))return false;
        // 一般ログや自由本文を返さない。マスク済で構造不適合の行も返さない。
        list.push_back({{"timestamp",row.at("timestamp")},{"level",row.at("level")},{"fields",row.at("fields")}});
        return list.size()==count;
    });
    reverse(list.begin(),list.end());return toValue(list);
}
template<int fixed=-1> Value record(int,Args a){
    lock_guard<mutex> lock(gate);
    auto& l=logs.get(a[0]);
    int severity=fixed<0?level(str(a[1]),false):fixed;
    if(severity<l.threshold) return hajimu_bool(false);
    l.append(makeEvent(l,severity,a[fixed<0?2:1],fixed<0?&a[3]:nullptr).dump()+"\n");
    return hajimu_bool(true);
}
}
PLUGIN("hajimu_log",
    API("開く","open",create,2), API("閉じる","close",dispose,1),
    API("ジョブ監査","audit_job",recordJob,7),
    API("操作監査","audit_operation",recordOperation,9),
    API("操作追跡","query_operation",queryOperation,3),
    API("回転設定","set_rotation",rotation,3), API("回転","rotate",rotateNow,1),
    API("レベル設定","set_level",threshold,2), API("有効","enabled",enabled,2),
    API("共通項目","set_context",context,2), API("記録","write",record<>,4),
    API("マスク設定","set_redaction",redaction,2),
    API("パスマスク設定","set_redaction_paths",redactionPaths,2),
    API("末尾","tail",readHistory,2), API("検索","query",readHistory,4),
    API("期間検索","query_range",readHistory,3), API("数値統計","stats",aggregate<history::Statistics>,3),
    API("項目別件数","count_by",aggregate<history::Groups>,3), API("子ロガー","with_context",withContext,2),
    API("時系列統計","time_series",groupedStats<true>,4), API("項目別統計","group_stats",groupedStats<false>,4),
    API("百分位数","percentiles",distribution<true>,4), API("度数分布","histogram",distribution<false>,4),
    API("世代点検","inspect_generations",inspectGenerations,1), API("一括記録","write_batch",writeBatch,2),
    API("追跡","trace",record<0>,2), API("デバッグ","debug",record<1>,2),
    API("情報","info",record<2>,2), API("警告","warn",record<3>,2),
    API("障害","error",record<4>,2), API("致命","fatal",record<5>,2))
