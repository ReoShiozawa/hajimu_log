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
