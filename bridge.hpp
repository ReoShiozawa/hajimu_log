#pragma once
#include "common.hpp"
#include "json.hpp"
using Json=nlohmann::json;

static Json convert(const Value& v,int depth=0){
    check(depth<=64,"入れ子が深すぎます");
    switch(v.type){
    case VALUE_NULL: return nullptr;
    case VALUE_BOOL: return bool(v.boolean);
    case VALUE_STRING: return str(v);
    case VALUE_NUMBER:{
        double x=num(v);
        if(trunc(x)==x && abs(x)<=9007199254740991.) return int64_t(x);
        return x;
    }
    case VALUE_ARRAY:{
        Json result=Json::array();
        for(int i=0;i<len(v);++i) result.push_back(convert(at(v,i),depth+1));
        return result;
    }
    case VALUE_DICT:{
        Json result=Json::object();
        for(int i=0;i<v.dict.length;++i)
            result[v.dict.keys[i]]=convert(v.dict.values[i],depth+1);
        return result;
    }
    default: throw runtime_error("未対応の値です");
    }
}

// 本体側で解放できる独立した値に変換する。辞書の索引は本体が初回参照時に作る。
static Value toValue(const Json& j){
    if(j.is_null()) return hajimu_null();
    if(j.is_boolean()) return hajimu_bool(j.get<bool>());
    if(j.is_number()) return hajimu_number(j.get<double>());
    if(j.is_string()) return textValue(j.get_ref<const string&>());
    if(j.is_array()){
        Value v=hajimu_array();
        for(auto& x:j) hajimu_array_push(&v,toValue(x));
        return v;
    }
    Value v{};
    v.type=VALUE_DICT;
    auto& d=v.dict;
    d.capacity=max(4,int(j.size()));
#if defined(_WIN32) && !defined(HAJIMU_HOST_UCRT)
    d.keys=static_cast<char**>(hostAllocate(size_t(d.capacity)*sizeof(char*)));
    d.values=static_cast<Value*>(hostAllocate(size_t(d.capacity)*sizeof(Value)));
#else
    d.keys=static_cast<char**>(calloc(d.capacity,sizeof(char*)));
    d.values=static_cast<Value*>(calloc(d.capacity,sizeof(Value)));
#endif
    check(d.keys && d.values,"メモリ不足");
    for(auto& [key,value]:j.items()){
        d.keys[d.length]=textValue(key).string.data;
        d.values[d.length++]=toValue(value);
    }
    return v;
}
