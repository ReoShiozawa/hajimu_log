#include <fcntl.h>
#ifndef _WIN32
#include <sys/file.h>
#endif
#include "bridge.hpp"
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

string foldKey(string s){
    for(auto& c:s) if(c>='A' && c<='Z') c+=32;
    return s;
}
struct Logger {
    string path;
    int threshold=2,limit=0,keep=3;
    Json context=Json::object();
    set<string> hidden;
    void mask(Json& data) const {
        if(data.is_array()){
            for(auto& item:data) mask(item);
        }else if(data.is_object()){
            for(auto& [key,value]:data.items()){
                if(hidden.count(foldKey(key))) value="[REDACTED]";
                else mask(value);
            }
        }
    }
    bool console() const {return path=="stdout" || path=="stderr";}
    string generation(int i) const {return i?path+"."+to_string(i):path;}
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
template<int fixed=-1> Value record(int,Args a){
    lock_guard<mutex> lock(gate);
    auto& l=logs.get(a[0]);
    int severity=fixed<0?level(str(a[1]),false):fixed;
    if(severity<l.threshold) return hajimu_bool(false);
    Json data=l.context;
    if(fixed<0) data.update(fields(a[3]));
    if(!l.hidden.empty()) l.mask(data);
    Json event={{"timestamp",timestamp()},{"level",levels[severity]},
                {"message",str(a[fixed<0?2:1])},{"fields",std::move(data)}};
    l.append(event.dump()+"\n");
    return hajimu_bool(true);
}
}
PLUGIN("hajimu_log",
    API("開く","open",create,2), API("閉じる","close",dispose,1),
    API("回転設定","set_rotation",rotation,3), API("回転","rotate",rotateNow,1),
    API("レベル設定","set_level",threshold,2), API("有効","enabled",enabled,2),
    API("共通項目","set_context",context,2), API("記録","write",record<>,4),
    API("マスク設定","set_redaction",redaction,2),
    API("追跡","trace",record<0>,2), API("デバッグ","debug",record<1>,2),
    API("情報","info",record<2>,2), API("警告","warn",record<3>,2),
    API("障害","error",record<4>,2), API("致命","fatal",record<5>,2))
