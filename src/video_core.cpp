#include "video_core.hpp"
#include "diagnostics.hpp"
#include "json.hpp"
#include "player.hpp"
#include "media_process.hpp"
#include "url_utils.hpp"
#include "video_links.hpp"
#include "playlist.hpp"
#ifdef _WIN32
#include "winhttp_download.hpp"
#else
#include <curl/curl.h>
#endif
#include <algorithm>
#include <cerrno>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <regex>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <unordered_set>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#endif

namespace cryget {
namespace {
#ifndef _WIN32
struct CurlDeleter { void operator()(CURL* handle) const { curl_easy_cleanup(handle); } };
using Curl=std::unique_ptr<CURL,CurlDeleter>;
struct Memory { std::string bytes; size_t maximum=12*1024*1024; };
size_t receive_text(char* bytes,size_t size,size_t count,void* context) {
    auto& out=*static_cast<Memory*>(context);const size_t amount=size*count;
    if(amount>out.maximum-out.bytes.size())return 0;
    out.bytes.append(bytes,amount);return amount;
}
struct Writer { FILE* file; int error=0; uint64_t received=0; };
size_t receive_file(char* bytes,size_t size,size_t count,void* context) {
    auto& writer=*static_cast<Writer*>(context);const auto written=std::fwrite(bytes,size,count,writer.file);
    if(written!=count)writer.error=errno;
    writer.received+=written*size;
    return written*size;
}
struct RangeInfo { uint64_t first=0,last=0,total=0; bool valid=false; };
size_t receive_range_header(char* bytes,size_t size,size_t count,void* context) {
    const size_t length=size*count;
    const std::string line(bytes,length);
    const auto colon=line.find(':');
    if(colon==std::string::npos)return length;
    std::string name=line.substr(0,colon);
    std::transform(name.begin(),name.end(),name.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
    if(name=="content-range") {
        unsigned long long first=0,last=0,total=0;
        if(std::sscanf(line.c_str()+colon+1," bytes %llu-%llu/%llu",&first,&last,&total)==3) {
            auto& range=*static_cast<RangeInfo*>(context);
            range={first,last,total,true};
        }
    }
    return length;
}
struct Transfer { const std::atomic<bool>* canceled; const Progress* progress=nullptr; };
int transfer_progress(void* context,curl_off_t total,curl_off_t received,curl_off_t,curl_off_t) {
    auto& t=*static_cast<Transfer*>(context);
    if(t.canceled&&t.canceled->load())return 1;
    if(t.progress&&*t.progress) {
        try {(*t.progress)(static_cast<uint64_t>(std::max<curl_off_t>(0,received)),static_cast<uint64_t>(std::max<curl_off_t>(0,total)));}
        catch(...) {return 1;} // Never unwind through libcurl's C callback.
    }
    return 0;
}
Curl make_request(const std::string& url) {
    Curl request(curl_easy_init());if(!request)throw std::runtime_error("Cannot initialize HTTP");
    curl_easy_setopt(request.get(),CURLOPT_URL,url.c_str());
    curl_easy_setopt(request.get(),CURLOPT_FOLLOWLOCATION,1L);
    curl_easy_setopt(request.get(),CURLOPT_MAXREDIRS,5L);
    curl_easy_setopt(request.get(),CURLOPT_CONNECTTIMEOUT,10L);
    curl_easy_setopt(request.get(),CURLOPT_LOW_SPEED_LIMIT,1024L);
    curl_easy_setopt(request.get(),CURLOPT_LOW_SPEED_TIME,30L);
    curl_easy_setopt(request.get(),CURLOPT_NOSIGNAL,1L);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(request.get(),CURLOPT_PROTOCOLS_STR,"https");
    curl_easy_setopt(request.get(),CURLOPT_REDIR_PROTOCOLS_STR,"https");
#else
    curl_easy_setopt(request.get(),CURLOPT_PROTOCOLS,CURLPROTO_HTTPS);
    curl_easy_setopt(request.get(),CURLOPT_REDIR_PROTOCOLS,CURLPROTO_HTTPS);
#endif
    curl_easy_setopt(request.get(),CURLOPT_USERAGENT,"Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 Chrome/130.0 Safari/537.36");
    curl_easy_setopt(request.get(),CURLOPT_REFERER,"https://www.youtube.com/");
    curl_easy_setopt(request.get(),CURLOPT_ACCEPT_ENCODING,"");
    return request;
}
#endif
std::string fetch_text(const std::string& url,const std::string& stage,const std::atomic<bool>* canceled) {
#ifdef _WIN32
    std::string page;
    auto result=winhttp_get(url,canceled,[&](const char* bytes,size_t count,uint64_t,uint64_t){
        if(count>12*1024*1024-page.size())throw std::runtime_error("Video information is too large");
        page.append(bytes,count);
    });
    log_event(stage,"http="+std::to_string(result.status)+" bytes="+std::to_string(page.size()));
    return page;
#else
    if(canceled&&canceled->load())throw std::runtime_error("Download canceled");
    auto request=make_request(url);Memory page;Transfer transfer{canceled};
    curl_easy_setopt(request.get(),CURLOPT_TIMEOUT,30L);
    curl_easy_setopt(request.get(),CURLOPT_WRITEFUNCTION,receive_text);
    curl_easy_setopt(request.get(),CURLOPT_WRITEDATA,&page);
    curl_easy_setopt(request.get(),CURLOPT_NOPROGRESS,0L);
    curl_easy_setopt(request.get(),CURLOPT_XFERINFOFUNCTION,transfer_progress);
    curl_easy_setopt(request.get(),CURLOPT_XFERINFODATA,&transfer);
    auto status=curl_easy_perform(request.get());long response=0;
    curl_easy_getinfo(request.get(),CURLINFO_RESPONSE_CODE,&response);
    log_event(stage,"curl="+std::to_string(status)+" http="+std::to_string(response)+" bytes="+std::to_string(page.bytes.size()));
    if(canceled&&canceled->load())throw std::runtime_error("Download canceled");
    if(status!=CURLE_OK)throw std::runtime_error(std::string("Cannot read video information: ")+curl_easy_strerror(status));
    if(response!=200)throw std::runtime_error("YouTube returned HTTP "+std::to_string(response));
    return page.bytes;
#endif
}

enum class PlayerClient { Android, WebEmbedded, Web };

std::string fetch_player_response(const std::string& page,const std::string& id,
                                  const std::atomic<bool>* canceled,PlayerClient client) {
    static const std::regex key_pattern(R"re("INNERTUBE_API_KEY"\s*:\s*"([A-Za-z0-9_-]{20,60})")re");
    static const std::regex version_pattern(R"re("INNERTUBE_CLIENT_VERSION"\s*:\s*"([0-9.]+)")re");
    std::smatch key_match,version_match;
    if(!std::regex_search(page,key_match,key_pattern))throw std::runtime_error("YouTube player API key was not found");
    const std::string name = client == PlayerClient::Android ? "ANDROID" :
                             client == PlayerClient::WebEmbedded ? "WEB_EMBEDDED_PLAYER" : "WEB";
    const std::string number = client == PlayerClient::Android ? "3" :
                               client == PlayerClient::WebEmbedded ? "56" : "1";
    const std::string version = client == PlayerClient::Android ? "21.26.364" :
        (std::regex_search(page,version_match,version_pattern) ? version_match[1].str() : "");
    if(version.empty())throw std::runtime_error("YouTube web client version was not found");
    const std::string agent = client == PlayerClient::Android ?
        "com.google.android.youtube/21.26.364 (Linux; U; Android 11) gzip" :
        client == PlayerClient::WebEmbedded ?
        "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/15.5 Safari/605.1.15,gzip(gfe)" : "";
    const std::string url="https://www.youtube.com/youtubei/v1/player?key="+key_match[1].str();
    const std::string extra = client == PlayerClient::Android ?
        ",\"androidSdkVersion\":30,\"osName\":\"Android\",\"osVersion\":\"11\"" : "";
    const std::string body="{\"videoId\":\""+id+"\",\"context\":{\"client\":{\"clientName\":\""+
        name+"\",\"clientVersion\":\""+version+"\""+extra+"}}}";
    log_event("video.player.client",name+" version="+version);
#ifdef _WIN32
    std::string response;
    auto result=winhttp_post_json(url,body,canceled,[&](const char* bytes,size_t count,uint64_t,uint64_t){
        if(count>12*1024*1024-response.size())throw std::runtime_error("Player response is too large");
        response.append(bytes,count);
    },agent,number,version);
    log_event("video.player.http","http="+std::to_string(result.status)+" bytes="+std::to_string(response.size()));
    return response;
#else
    Curl request=make_request(url);Memory response;Transfer transfer{canceled};
    if(!agent.empty())curl_easy_setopt(request.get(),CURLOPT_USERAGENT,agent.c_str());
    curl_easy_setopt(request.get(),CURLOPT_TIMEOUT,30L);
    curl_easy_setopt(request.get(),CURLOPT_POSTFIELDS,body.c_str());
    curl_easy_setopt(request.get(),CURLOPT_POSTFIELDSIZE,static_cast<long>(body.size()));
    curl_slist* headers=curl_slist_append(nullptr,"Content-Type: application/json");
    headers=curl_slist_append(headers,("X-YouTube-Client-Name: "+number).c_str());
    headers=curl_slist_append(headers,("X-YouTube-Client-Version: "+version).c_str());
    curl_easy_setopt(request.get(),CURLOPT_HTTPHEADER,headers);
    curl_easy_setopt(request.get(),CURLOPT_WRITEFUNCTION,receive_text);
    curl_easy_setopt(request.get(),CURLOPT_WRITEDATA,&response);
    curl_easy_setopt(request.get(),CURLOPT_NOPROGRESS,0L);
    curl_easy_setopt(request.get(),CURLOPT_XFERINFOFUNCTION,transfer_progress);
    curl_easy_setopt(request.get(),CURLOPT_XFERINFODATA,&transfer);
    const auto status=curl_easy_perform(request.get());long http=0;
    curl_easy_getinfo(request.get(),CURLINFO_RESPONSE_CODE,&http);
    curl_slist_free_all(headers);
    log_event("video.player.http","curl="+std::to_string(status)+" http="+std::to_string(http)+" bytes="+std::to_string(response.bytes.size()));
    if(status!=CURLE_OK||http!=200)throw std::runtime_error("Cannot read YouTube player response");
    return response.bytes;
#endif
}
std::string extract_object(const std::string& page,size_t opening) {
    if(opening==std::string::npos||page[opening]!='{')throw std::runtime_error("Video metadata was not found");
    int depth=0;bool in_string=false,escaped=false;
    for(size_t i=opening;i<page.size();++i){char c=page[i];
        if(in_string){if(escaped)escaped=false;else if(c=='\\')escaped=true;else if(c=='"')in_string=false;}
        else if(c=='"')in_string=true;else if(c=='{')++depth;else if(c=='}'&&--depth==0)return page.substr(opening,i-opening+1);
    }
    throw std::runtime_error("Video metadata is incomplete");
}

std::string json_quote(const std::string& value) {
    std::string out="\"";
    for(unsigned char c:value) {
        if(c=='"'||c=='\\'){out+='\\';out+=static_cast<char>(c);}
        else if(c<0x20){static const char hex[]="0123456789abcdef";out+="\\u00";out+=hex[c>>4];out+=hex[c&15];}
        else out+=static_cast<char>(c);
    }
    out+='"';return out;
}

std::string post_json(const std::string& url,const std::string& body,const std::atomic<bool>* canceled,
                      const std::string& client_version) {
#ifdef _WIN32
    std::string response;
    const auto result=winhttp_post_json(url,body,canceled,[&](const char* bytes,size_t count,uint64_t,uint64_t){
        if(count>12*1024*1024-response.size())throw std::runtime_error("YouTube playlist response is too large");
        response.append(bytes,count);
    },{},"1",client_version);
    if(result.status!=200)throw std::runtime_error("Cannot read the next YouTube playlist page");
    return response;
#else
    Curl request=make_request(url);Memory response;Transfer transfer{canceled};
    curl_easy_setopt(request.get(),CURLOPT_TIMEOUT,30L);
    curl_easy_setopt(request.get(),CURLOPT_POSTFIELDS,body.c_str());
    curl_easy_setopt(request.get(),CURLOPT_POSTFIELDSIZE,static_cast<long>(body.size()));
    curl_slist* headers=curl_slist_append(nullptr,"Content-Type: application/json");
    headers=curl_slist_append(headers,"X-YouTube-Client-Name: 1");
    headers=curl_slist_append(headers,("X-YouTube-Client-Version: "+client_version).c_str());
    curl_easy_setopt(request.get(),CURLOPT_HTTPHEADER,headers);
    curl_easy_setopt(request.get(),CURLOPT_WRITEFUNCTION,receive_text);
    curl_easy_setopt(request.get(),CURLOPT_WRITEDATA,&response);
    curl_easy_setopt(request.get(),CURLOPT_NOPROGRESS,0L);
    curl_easy_setopt(request.get(),CURLOPT_XFERINFOFUNCTION,transfer_progress);
    curl_easy_setopt(request.get(),CURLOPT_XFERINFODATA,&transfer);
    const auto status=curl_easy_perform(request.get());long http=0;
    curl_easy_getinfo(request.get(),CURLINFO_RESPONSE_CODE,&http);curl_slist_free_all(headers);
    if(status!=CURLE_OK||http!=200)throw std::runtime_error("Cannot read the next YouTube playlist page");
    return response.bytes;
#endif
}

std::vector<std::string> fetch_mix_playlist(const std::string& id,const std::string& seed,
                                            const std::atomic<bool>* canceled) {
    const auto page=fetch_text("https://www.youtube.com/watch?v="+seed+"&list="+id,
                               "playlist.mix.page",canceled);
    const auto data=parse_playlist_page(page);
    auto panel=collect_mix_playlist_page(data,id);
    if(panel.ids.empty())throw std::runtime_error("YouTube Mix did not provide an accessible video list");
    static const std::regex key_pattern(R"re("INNERTUBE_API_KEY"\s*:\s*"([A-Za-z0-9_-]{20,60})")re");
    static const std::regex version_pattern(R"re("INNERTUBE_CLIENT_VERSION"\s*:\s*"([0-9.]+)")re");
    std::smatch key_match,version_match;
    const bool has_config=std::regex_search(page,key_match,key_pattern)&&
                          std::regex_search(page,version_match,version_pattern);
    std::vector<std::string> ids;
    std::unordered_set<std::string> seen;
    for(const auto& video_id:panel.ids)if(seen.insert(video_id).second)ids.push_back(video_id);
    if(has_config) {
        const std::string next="https://www.youtube.com/youtubei/v1/next?key="+key_match[1].str();
        for(size_t page_number=0;page_number<200&&ids.size()<5000;++page_number) {
            if(canceled&&canceled->load())throw std::runtime_error("Download canceled");
            const std::string body="{\"context\":{\"client\":{\"clientName\":\"WEB\",\"clientVersion\":"+
                json_quote(version_match[1].str())+"}},\"playlistId\":"+json_quote(id)+
                ",\"videoId\":"+json_quote(panel.last_id)+",\"index\":"+
                std::to_string(panel.next_index)+",\"params\":"+json_quote(panel.next_params)+"}";
            const auto response=post_json(next,body,canceled,version_match[1].str());
            auto next_panel=collect_mix_playlist_page(JsonParser(response).parse(),id);
            if(next_panel.ids.empty())break;
            size_t added=0;
            for(const auto& video_id:next_panel.ids)if(seen.insert(video_id).second) {
                ids.push_back(video_id);++added;
                if(ids.size()==5000)break;
            }
            if(!added||next_panel.last_id==panel.last_id)break;
            panel=std::move(next_panel);
        }
    }
    std::vector<std::string> urls;urls.reserve(ids.size());
    for(const auto& video_id:ids)urls.push_back("https://www.youtube.com/watch?v="+video_id);
    log_event("playlist.mix.expanded","id="+id+" videos="+std::to_string(urls.size()));
    return urls;
}

std::vector<std::string> fetch_playlist(const std::string& id,const std::string& requested_seed,
                                        const std::atomic<bool>* canceled) {
    if(id.rfind("RD",0)==0) {
        std::string seed=requested_seed;
        if(seed.empty()&&id.size()==13&&valid_playlist_video_id(id.substr(2)))seed=id.substr(2);
        if(seed.empty()&&id.size()==15&&id.rfind("RDMM",0)==0&&
           valid_playlist_video_id(id.substr(4)))seed=id.substr(4);
        if(valid_playlist_video_id(seed))return fetch_mix_playlist(id,seed,canceled);
    }
    const auto page=fetch_text("https://www.youtube.com/playlist?list="+id,"playlist.page",canceled);
    std::vector<std::string> ids;std::string continuation;
    try { collect_playlist_items(parse_playlist_page(page),ids,continuation); }
    catch (const std::exception& error) { log_event("playlist.page.parse_error", error.what()); }
    log_event("playlist.page.items", "id="+id+" count="+std::to_string(ids.size()));
    static const std::regex key_pattern(R"re("INNERTUBE_API_KEY"\s*:\s*"([A-Za-z0-9_-]{20,60})")re");
    static const std::regex version_pattern(R"re("INNERTUBE_CLIENT_VERSION"\s*:\s*"([0-9.]+)")re");
    std::smatch key_match,version_match;
    const bool has_config=std::regex_search(page,key_match,key_pattern)&&std::regex_search(page,version_match,version_pattern);
    log_event("playlist.config", "id="+id+" api_key="+(key_match.empty()?"no":"yes")+
              " client_version="+(version_match.empty()?"no":"yes"));
    const std::string browse="https://www.youtube.com/youtubei/v1/browse?key="+(key_match.empty()?std::string{}:key_match[1].str());
    if(ids.empty()&&has_config) {
        // Some page variants omit the list from ytInitialData. Request the
        // public playlist using the same browse API used for later pages.
        const std::string body="{\"context\":{\"client\":{\"clientName\":\"WEB\",\"clientVersion\":"+json_quote(version_match[1].str())+"}},\"browseId\":"+json_quote("VL"+id)+"}";
        const auto response=post_json(browse,body,canceled,version_match[1].str());
        continuation.clear();
        const auto data=JsonParser(response).parse();
        collect_playlist_items(data,ids,continuation);
        if(ids.empty())collect_playlist_video_ids(data,ids);
        log_event("playlist.browse.items", "id="+id+" count="+std::to_string(ids.size())+
                  " shape="+playlist_response_shape(data));
    }
    if(!continuation.empty()&&!has_config)
        throw std::runtime_error("YouTube playlist pagination data is unavailable");
    std::unordered_set<std::string> seen_tokens;
    while(!continuation.empty()&&ids.size()<5000) {
        if(canceled&&canceled->load())throw std::runtime_error("Download canceled");
        if(!seen_tokens.insert(continuation).second)throw std::runtime_error("YouTube playlist pagination repeated");
        const std::string body="{\"context\":{\"client\":{\"clientName\":\"WEB\",\"clientVersion\":"+json_quote(version_match[1].str())+"}},\"continuation\":"+json_quote(continuation)+"}";
        const auto response=post_json(browse,body,canceled,version_match[1].str());
        const auto data=JsonParser(response).parse();continuation.clear();collect_playlist_items(data,ids,continuation);
    }
    if(ids.empty())throw std::runtime_error("The YouTube playlist has no accessible videos");
    if(ids.size()>5000)ids.resize(5000);
    std::vector<std::string> urls;urls.reserve(ids.size());
    for(const auto& video_id:ids)urls.push_back("https://www.youtube.com/watch?v="+video_id);
    log_event("playlist.expanded","id="+id+" videos="+std::to_string(urls.size()));
    return urls;
}
std::string safe_filename(const std::string& title, const std::string& id) {
    std::string result;
    for (size_t index = 0; index < title.size();) {
        const unsigned char c = static_cast<unsigned char>(title[index]);
        const size_t length = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        if (result.size() + length > 160 || index + length > title.size()) break;
        if (c < 32 || c == '<' || c == '>' || c == ':' || c == '"' || c == '/' ||
            c == '\\' || c == '|' || c == '?' || c == '*') result += '_';
        else result.append(title, index, length);
        index += length;
    }
    while (!result.empty() && (result.back() == ' ' || result.back() == '.')) result.pop_back();
    if (result.empty()) result = "video";
    return result + " [" + id + "].mp4";
}

} // namespace

std::filesystem::path checked_folder(const std::string& utf8) {
    log_event("folder.check", utf8);
    if (utf8.empty()) throw std::runtime_error("Choose a download folder");
    std::error_code error;
    std::string expanded = utf8;
    std::filesystem::path input_path;
    if (expanded[0] == '~' && (expanded.size() == 1 || expanded[1] == '/' || expanded[1] == '\\')) {
#ifdef _WIN32
        const DWORD needed = GetEnvironmentVariableW(L"USERPROFILE", nullptr, 0);
        if (needed > 1) {
            std::wstring home(needed, L'\0');
            const DWORD written = GetEnvironmentVariableW(L"USERPROFILE", home.data(), needed);
            if (written > 0 && written < needed) {
                home.resize(written);
                input_path = std::filesystem::path(home);
                if (expanded.size() > 2) input_path /= std::filesystem::u8path(expanded.substr(2));
            }
        }
#else
        const char* home = std::getenv("HOME");
        if (home) expanded = std::string(home) + expanded.substr(1);
#endif
    }
    if (input_path.empty()) input_path = std::filesystem::u8path(expanded);
    auto path = std::filesystem::absolute(input_path, error);
    if (error) throw std::runtime_error("Invalid download folder: " + error.message());
    path = std::filesystem::weakly_canonical(path, error);
    if (error) throw std::runtime_error("Cannot read download folder: " + error.message());
    const bool directory = std::filesystem::is_directory(path, error);
    if (error) throw std::runtime_error("Cannot access download folder: " + error.message());
    if (!directory)
        throw std::runtime_error("Download folder does not exist: " + utf8);
    log_event("folder.ready", path_utf8(path));
    return path;
}

namespace {
std::string player_address(std::string path) {
    if(path.rfind("//",0)==0)path="https:"+path;
    else if(path.rfind("/",0)==0)path="https://www.youtube.com"+path;
    if(path.rfind("https://www.youtube.com/s/player/",0)!=0&&path.rfind("https://youtube.com/s/player/",0)!=0)
        throw std::runtime_error("Invalid YouTube player address");
    return path;
}
Format parse_format(const Json& entry) {
    Format f;f.url=entry.get("url").string;f.cipher=entry.get("signatureCipher").string;
    if(f.cipher.empty())f.cipher=entry.get("cipher").string;
    f.mime_type=entry.get("mimeType").string;f.height=static_cast<int>(entry.get("height").number);
    f.bitrate=static_cast<int>(entry.get("bitrate").number);
    f.has_audio=entry.get("audioQuality").is_string()||entry.get("audioSampleRate").is_string();
    int itag=static_cast<int>(entry.get("itag").number);
    f.has_audio=f.has_audio||itag==18||itag==22||itag==37||itag==38;
    try{f.content_length=std::stoull(entry.get("contentLength").string);}catch(const std::exception&){}
    return f;
}
bool challenged(const std::string& url,const std::string& cipher) {
    return !query_value(cipher,"s").empty()||!url_parameter(url.empty()?query_value(cipher,"url"):url,"n").empty();
}
std::string prepared_player(const std::string& url,const std::atomic<bool>* canceled) {
    static std::mutex mutex;static std::map<std::string,std::string> cache;
    const auto address=player_address(url);
    {std::lock_guard lock(mutex);const auto f=cache.find(address);if(f!=cache.end())return f->second;}
    log_event("player.fetch",address);
    auto source=fetch_text(address,"player.http",canceled);
    auto prepared=PlayerSolver::prepare(source,canceled);
    {std::lock_guard lock(mutex);if(cache.size()>=3)cache.erase(cache.begin());cache[address]=prepared;}
    return prepared;
}
struct TemporaryDirectory {
    std::filesystem::path path;
    explicit TemporaryDirectory(const std::filesystem::path& folder) {
        std::random_device random;
        for(int i=0;i<16;++i){auto candidate=folder/(".cryget-"+std::to_string(random())+"-"+std::to_string(random()));std::error_code error;
            if(std::filesystem::create_directory(candidate,error)){path=std::move(candidate);return;}
            if(error&&error!=std::errc::file_exists)throw std::runtime_error("Cannot create temporary download folder: "+error.message());
        }
        throw std::runtime_error("Cannot reserve a temporary download folder");
    }
    ~TemporaryDirectory(){std::error_code ignored;std::filesystem::remove_all(path,ignored);}
};
uint64_t fetch_media(const std::string& url,const std::filesystem::path& path,const std::atomic<bool>& canceled,const Progress& progress,uint64_t expected_length) {
    if(canceled.load())throw std::runtime_error("Download canceled");
#ifdef _WIN32
    constexpr uint64_t chunk_size=1024*1024;
    FILE* file=_wfopen(path.c_str(),L"wb");
    if(!file){const int error=errno;log_event("download.file_error",path_utf8(path)+" errno="+std::to_string(error));
        throw std::runtime_error("Cannot create download file: "+std::error_code(error,std::generic_category()).message());}
    try {
        uint64_t received_total=0,total=expected_length;
        size_t chunks=0;
        for(;;) {
            const uint64_t last=total?std::min(total-1,received_total+chunk_size-1):received_total+chunk_size-1;
            HttpResult result;
            int retries=0,stalled_retries=0;
            for(;;) {
                uint64_t partial_received=0;
                try {
                    result=winhttp_get_range(url,received_total,last,&canceled,
                        [&,base=received_total](const char* bytes,size_t count,uint64_t received,uint64_t reported_total){
                            if(std::fwrite(bytes,1,count,file)!=count)throw std::runtime_error("Cannot write download file");
                            partial_received+=count;
                            if(reported_total)total=reported_total;
                            if(progress)progress(base+received,total);
                        });
                    break;
                } catch(const std::exception& error) {
                    const std::string message=error.what();
                    const bool interrupted=message=="Incomplete media byte range" ||
                                           message.find("Windows error 12002")!=std::string::npos ||
                                           message.find("Windows error 12007")!=std::string::npos ||
                                           message.find("Windows error 12029")!=std::string::npos ||
                                           message.find("Windows error 12030")!=std::string::npos ||
                                           message.find("Windows error 12031")!=std::string::npos;
                    if(canceled.load()||!interrupted)throw;
                    const uint64_t remaining=last-received_total+1;
                    const bool keep_partial=partial_received>0&&partial_received<remaining;
                    if(++retries>12 || (!keep_partial && ++stalled_retries>3))throw;
                    if(keep_partial)stalled_retries=0;
                    log_event("download.retry","offset="+std::to_string(received_total)+
                              " kept="+std::to_string(keep_partial?partial_received:0)+
                              " attempt="+std::to_string(retries)+" reason="+message);
                    if(std::fflush(file)!=0 ||
                       (!keep_partial && (_chsize_s(_fileno(file),received_total)!=0 ||
                                         _fseeki64(file,static_cast<__int64>(received_total),SEEK_SET)!=0)))
                        throw std::runtime_error("Cannot reset interrupted download");
                    if(keep_partial)received_total+=partial_received;
                    for(int step=0;step<5*std::min(retries,4);++step) {
                        if(canceled.load())throw std::runtime_error("Download canceled");
                        Sleep(100);
                    }
                }
            }
            ++chunks;
            if(result.status==200) {
                received_total=result.received;
                total=result.content_length?result.content_length:received_total;
                break;
            }
            if(!result.received||!result.total_length)throw std::runtime_error("Incomplete media byte range");
            total=result.total_length;
            received_total+=result.received;
            if(progress)progress(received_total,total);
            if(received_total>=total)break;
        }
        if(!received_total||received_total!=total)throw std::runtime_error("Incomplete media download");
        if(std::fclose(file)!=0){file=nullptr;throw std::runtime_error("Cannot finish writing the video file");}
        file=nullptr;
        log_event("download.transfer","bytes="+std::to_string(received_total)+" chunks="+std::to_string(chunks));
        return received_total;
    } catch(...) {if(file)std::fclose(file);throw;}
#else
    constexpr uint64_t chunk_size=8*1024*1024;
    auto request=make_request(url);
    FILE* file=std::fopen(path.c_str(),"wb");
    if(!file){const int e=errno;log_event("download.file_error",path_utf8(path)+" errno="+std::to_string(e));throw std::runtime_error("Cannot create download file: "+std::error_code(e,std::generic_category()).message());}
    Writer writer{file};Transfer transfer{&canceled};RangeInfo range;
    curl_easy_setopt(request.get(),CURLOPT_WRITEFUNCTION,receive_file);curl_easy_setopt(request.get(),CURLOPT_WRITEDATA,&writer);
    curl_easy_setopt(request.get(),CURLOPT_HEADERFUNCTION,receive_range_header);curl_easy_setopt(request.get(),CURLOPT_HEADERDATA,&range);
    curl_easy_setopt(request.get(),CURLOPT_NOPROGRESS,0L);curl_easy_setopt(request.get(),CURLOPT_XFERINFOFUNCTION,transfer_progress);curl_easy_setopt(request.get(),CURLOPT_XFERINFODATA,&transfer);
    uint64_t received_total=0,total=expected_length,confirmed_total=0;
    size_t chunks=0;
    try {
        for(;;) {
            const uint64_t last=total?std::min(total-1,received_total+chunk_size-1):received_total+chunk_size-1;
            CURLcode status=CURLE_OK;long response=0;
            int retries=0,stalled_retries=0;
            for(;;) {
                const std::string bytes=std::to_string(received_total)+"-"+std::to_string(last);
                curl_easy_setopt(request.get(),CURLOPT_RANGE,bytes.c_str());
                writer.received=0;writer.error=0;range={};
                Progress chunk_progress=[&,base=received_total](uint64_t received,uint64_t){
                    if(progress)progress(base+received,total);
                };
                transfer.progress=&chunk_progress;
                status=curl_easy_perform(request.get());response=0;
                curl_easy_getinfo(request.get(),CURLINFO_RESPONSE_CODE,&response);
                if(canceled.load())throw std::runtime_error("Download canceled");
                const bool retryable=status==CURLE_PARTIAL_FILE||status==CURLE_RECV_ERROR||
                    status==CURLE_OPERATION_TIMEDOUT||status==CURLE_COULDNT_CONNECT||
                    status==CURLE_GOT_NOTHING||status==CURLE_SEND_ERROR;
                if(status==CURLE_OK||writer.error||!retryable||(response!=206&&response!=0))break;
                const bool valid_range=range.valid&&range.first==received_total&&
                    range.last>=range.first&&range.last<=last&&range.total>range.last&&
                    (!confirmed_total||range.total==confirmed_total);
                const uint64_t expected=valid_range?range.last-range.first+1:0;
                const bool keep_partial=valid_range&&writer.received>0&&writer.received<expected;
                if(++retries>12||(!keep_partial&&++stalled_retries>3))break;
                if(keep_partial)stalled_retries=0;
                log_event("download.retry","offset="+std::to_string(received_total)+
                          " kept="+std::to_string(keep_partial?writer.received:0)+
                          " attempt="+std::to_string(retries)+" curl="+std::to_string(status));
                if(std::fflush(file)!=0)throw std::runtime_error("Cannot flush interrupted download");
                if(keep_partial) {
                    confirmed_total=range.total;
                    received_total+=writer.received;
                }
                else if(ftruncate(fileno(file),static_cast<off_t>(received_total))!=0||
                        fseeko(file,static_cast<off_t>(received_total),SEEK_SET)!=0)
                    throw std::runtime_error("Cannot reset interrupted download");
                for(int step=0;step<5*std::min(retries,4);++step) {
                    if(canceled.load())throw std::runtime_error("Download canceled");
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
            }
            ++chunks;
            if(status!=CURLE_OK||writer.error||(response!=200&&response!=206)) {
                log_event("download.transfer.error","offset="+std::to_string(received_total)+" curl="+std::to_string(status)+" http="+std::to_string(response));
                if(status!=CURLE_OK)throw std::runtime_error(std::string("Download failed: ")+curl_easy_strerror(status));
                if(writer.error)throw std::runtime_error("Cannot write download file");
                throw std::runtime_error("Media server returned HTTP "+std::to_string(response));
            }
            if(response==200) {
                if(received_total)throw std::runtime_error("Media server ignored a later byte range");
                received_total=writer.received;
                total=received_total;
                break;
            }
            if(!range.valid||range.first!=received_total||range.last<range.first||
               range.last>last||range.total<=range.last||
               (confirmed_total&&range.total!=confirmed_total)||
               writer.received!=range.last-range.first+1)
                throw std::runtime_error("Invalid media Content-Range");
            confirmed_total=range.total;
            total=range.total;
            received_total+=writer.received;
            if(progress)progress(received_total,total);
            if(received_total>=total)break;
        }
        if(!received_total||received_total!=total)throw std::runtime_error("Incomplete media download");
        if(std::fclose(file)!=0){file=nullptr;throw std::runtime_error("Cannot finish writing the video file");}
        file=nullptr;
        log_event("download.transfer","bytes="+std::to_string(received_total)+" chunks="+std::to_string(chunks));
        return received_total;
    } catch(...) {if(file)std::fclose(file);throw;}
#endif
}
void publish_file(const std::filesystem::path& temporary,const std::filesystem::path& output) {
#ifdef _WIN32
    if(!MoveFileW(temporary.c_str(),output.c_str()))throw std::runtime_error("Cannot save finished video (Windows error "+std::to_string(GetLastError())+")");
#else
    // link() publishes atomically and refuses to replace an existing user file.
    if(link(temporary.c_str(),output.c_str())!=0)throw std::runtime_error("Cannot save finished video: "+std::error_code(errno,std::generic_category()).message());
    std::error_code ignored;std::filesystem::remove(temporary,ignored);
#endif
}
} // namespace

namespace {
Video parse_player_data(const Json& response,const std::string& id,const std::string& page) {
    const auto status=response.get("playabilityStatus").get("status").string;
    if(!status.empty()&&status!="OK") {
        const auto reason=response.get("playabilityStatus").get("reason").string;
        throw std::runtime_error("Video unavailable: "+(reason.empty()?status:reason));
    }
    Video video;video.id=id;video.title=response.get("videoDetails").get("title").string;if(video.title.empty())video.title=id;
    const auto& streaming=response.get("streamingData");
    for(const char* collection:{"formats","adaptiveFormats"})for(const auto& entry:streaming.get(collection).array) {
        if(!entry.get("drmFamilies").array.empty())continue;
        auto f=parse_format(entry);if(f.url.empty()&&f.cipher.empty())continue;
        if(f.mime_type.find("video/mp4")==0)video.formats.push_back(std::move(f));
        else if(f.mime_type.find("audio/mp4")==0)video.audio_formats.push_back(std::move(f));
    }
    std::string player=response.get("assets").get("js").string;
    if(player.empty()) {
        static const std::regex pattern(R"re("(?:jsUrl|PLAYER_JS_URL)"\s*:\s*("(?:\\.|[^"\\])*"))re");
        std::smatch match;if(std::regex_search(page,match,pattern))player=JsonParser(match[1].str()).parse().string;
    }
    if(player.empty()) {
        static const std::regex pattern(R"re(<script[^>]+src="([^" ]*/s/player/[^" ]+\.js)")re");
        std::smatch match;if(std::regex_search(page,match,pattern))player=match[1].str();
    }
    if(!player.empty())video.player_url=player_address(player);
    return video;
}
}

Video parse_watch_page(const std::string& page,const std::string& id) {
    const auto start=page.find("ytInitialPlayerResponse");
    if(start==std::string::npos)throw std::runtime_error("YouTube player data is unavailable");
    const auto opening=page.find('{',start+23);
    return parse_player_data(JsonParser(extract_object(page,opening)).parse(),id,page);
}

std::vector<std::string> expand_video_links(const std::string& input,const std::atomic<bool>* canceled) {
    std::istringstream stream(input);std::string token;std::vector<std::string> output;
    std::unordered_set<std::string> seen;size_t tokens=0;
    while(stream>>token) {
        if(canceled&&canceled->load())throw std::runtime_error("Playlist parsing canceled");
        if(++tokens>100)return {};
        if(auto list=youtube_playlist_id(token);!list.empty()) {
            const auto video_url=youtube_url(token);
            const auto seed=video_url.empty()?std::string{}:video_url.substr(video_url.find_last_of('=')+1);
            for(auto& url:fetch_playlist(list,seed,canceled))if(seen.insert(url).second) {
                if(output.size()>=5000)throw std::runtime_error("A batch can contain at most 5000 playlist videos");
                output.push_back(std::move(url));
            }
        } else if(auto url=youtube_url(token);!url.empty()) {
            if(seen.insert(url).second)output.push_back(std::move(url));
        } else return {};
    }
    if(canceled&&canceled->load())throw std::runtime_error("Playlist parsing canceled");
    return output;
}

Format choose_format(const Video& video,int maximum_height,bool allow_merge) {
    const bool can_merge=allow_merge&&!video.audio_formats.empty();
    std::vector<const Format*> available;
    for(const auto& f:video.formats)if(f.has_audio||can_merge)available.push_back(&f);
    if(available.empty()) {
        if(!video.formats.empty()&&!video.audio_formats.empty())throw std::runtime_error("No compatible MP4 audio and video streams are available");
        throw std::runtime_error("YouTube did not provide a supported MP4 stream for this video");
    }
    const Format* best=nullptr;
    for(const auto* f:available){if(maximum_height>0&&f->height>maximum_height)continue;if(!best||f->height>best->height||(f->height==best->height&&f->bitrate>best->bitrate))best=f;}
    if(!best)best=*std::min_element(available.begin(),available.end(),[](const auto* a,const auto* b){return a->height<b->height;});
    Format result=*best;
    if(!result.has_audio) {
        const auto& audio=*std::max_element(video.audio_formats.begin(),video.audio_formats.end(),[](const auto& a,const auto& b){return a.bitrate<b.bitrate;});
        result.audio_url=audio.url;result.audio_cipher=audio.cipher;result.audio_length=audio.content_length;
    }
    log_event("format.selected","height="+std::to_string(result.height)+" merge="+(result.has_audio?"no":"yes"));
    return result;
}
Video inspect_video(const std::string& id,const std::atomic<bool>* canceled) {
    if(id.size()!=11||!std::all_of(id.begin(),id.end(),[](unsigned char c){return(c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-';}))throw std::runtime_error("Invalid YouTube video ID");
    log_event("video.inspect.start",id);
    const auto page=fetch_text("https://www.youtube.com/watch?v="+id,"video.inspect.http",canceled);
    Video video;
    std::string page_error;
    try { video=parse_watch_page(page,id); }
    catch(const std::exception& error) { page_error=error.what(); }
    const auto usable_mp4=[](const Video& candidate) {
        return !candidate.formats.empty()&&(!candidate.audio_formats.empty()||
            std::any_of(candidate.formats.begin(),candidate.formats.end(),[](const Format& f){return f.has_audio;}));
    };
    const bool needs_fallback=!page_error.empty()||!usable_mp4(video);
    std::string fallback_error;
    if(needs_fallback) {
        for(const auto client:{PlayerClient::Android,PlayerClient::WebEmbedded,PlayerClient::Web}) {
            try {
                auto response=fetch_player_response(page,id,canceled,client);
                auto alternative=parse_player_data(JsonParser(response).parse(),id,page);
                if(usable_mp4(alternative)) { video=std::move(alternative); break; }
                log_event("video.player.empty","No usable MP4 streams");
            } catch(const std::exception& error) {
                if(canceled&&canceled->load())throw;
                fallback_error=error.what();
                log_event("video.player.fallback_error",fallback_error);
            }
        }
    }
    if(!usable_mp4(video)) {
        if(!page_error.empty())throw std::runtime_error(page_error);
        if(!fallback_error.empty())throw std::runtime_error(fallback_error);
        throw std::runtime_error("YouTube did not expose downloadable MP4 URLs for this video");
    }
    log_event("video.inspect.ready",id+" video_formats="+std::to_string(video.formats.size())+" audio_formats="+std::to_string(video.audio_formats.size()));return video;
}
std::filesystem::path download_video(const Video& video,const Format& format,const std::filesystem::path& folder,std::atomic<bool>& canceled,Progress progress) {
    const auto target=checked_folder(path_utf8(folder));
    const auto output=target/std::filesystem::u8path(safe_filename(video.title,video.id));
    log_event("download.start",video.id+" path="+path_utf8(output)+" height="+std::to_string(format.height));
    if(std::filesystem::exists(output))throw std::runtime_error("Output file already exists");
    std::unique_ptr<PlayerSolver> solver;
    if(challenged(format.url,format.cipher)||challenged(format.audio_url,format.audio_cipher)) {
        if(video.player_url.empty())throw std::runtime_error("YouTube did not provide the player script needed for this video");
        solver=std::make_unique<PlayerSolver>(prepared_player(video.player_url,&canceled),&canceled);
    }
    const auto video_url=resolve_media_url(format.url,format.cipher,solver.get());
    const bool merge=!format.has_audio;
    const auto audio_url=merge?resolve_media_url(format.audio_url,format.audio_cipher,solver.get()):std::string{};
    solver.reset(); // Release the player heap before downloading media.
    TemporaryDirectory temporary(target);auto media=temporary.path/"video.mp4";
    const uint64_t total=format.content_length&&(!merge||format.audio_length)?format.content_length+(merge?format.audio_length:0):0;
    const auto bytes=fetch_media(video_url,media,canceled,[&](uint64_t received,uint64_t reported){if(progress)progress(received,total?total:(merge?0:reported));},format.content_length);
    if(merge) {
        auto audio=temporary.path/"audio.m4a";
        fetch_media(audio_url,audio,canceled,[&](uint64_t received,uint64_t reported){if(progress)progress(bytes+received,total?total:(reported?bytes+reported:0));},format.audio_length);
        auto merged=temporary.path/"merged.mp4";merge_media(media,audio,merged,canceled);media=merged;
    }
    if(canceled.load())throw std::runtime_error("Download canceled");
    try{publish_file(media,output);}catch(const std::exception& error){log_event("download.publish_error",error.what());throw;}
    log_event("download.complete",video.id+" path="+path_utf8(output));return output;
}
} // namespace cryget
