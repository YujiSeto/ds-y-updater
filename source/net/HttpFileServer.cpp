#include "HttpFileServer.h"
#include "Manifest.h"
#include "SdStorage.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include <nds.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

namespace net
{
    namespace
    {
        // Compact, modern dark Web UI served straight from the Nintendo DS
        const char kWebUiHtml[] = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>DS Y Wi-Fi Drop</title>
<style>
*{box-sizing:border-box}body{margin:0;background:#101218;color:#f4f6fa;font-family:-apple-system,system-ui,sans-serif;padding:16px}
.wrap{max-width:720px;margin:0 auto}.hdr{display:flex;align-items:center;justify-content:space-between;gap:12px;margin-bottom:14px}
h1{font-size:1.15rem;margin:0;letter-spacing:-.02em}.pill{background:#1b1f2a;border:1px solid #2c3345;border-radius:99px;padding:4px 10px;font-size:.78rem;color:#9aa3b5}
.bar{display:flex;flex-wrap:wrap;gap:6px;margin-bottom:12px}
button,.btn{background:#1d2230;color:#f4f6fa;border:1px solid #30384c;border-radius:8px;padding:7px 12px;font-size:.84rem;cursor:pointer;text-decoration:none}
button:hover,.btn:hover{border-color:#70b8f8}.pri{background:#70b8f8;color:#0d1016;border-color:#70b8f8;font-weight:600}
.drop{border:1.5px dashed #39445e;background:#161922;border-radius:12px;padding:18px;text-align:center;margin-bottom:14px;cursor:pointer}
.drop.over{border-color:#70b8f8;background:#1b2434}
.prog{height:8px;background:#222838;border-radius:99px;overflow:hidden;margin-top:10px;display:none}
.prog>div{height:100%;width:0;background:#50d898;transition:width .12s}
.st{font-size:.82rem;color:#9aa3b5;margin-top:8px;min-height:1.1em}
.card{background:#161922;border:1px solid #262d3d;border-radius:12px;overflow:hidden}
.row{display:flex;align-items:center;justify-content:space-between;gap:8px;padding:10px 12px;border-bottom:1px solid #212736}
.row:last-child{border-bottom:none}.nm{font-size:.9rem;word-break:break-all;cursor:pointer;flex:1}
.dir{color:#70b8f8;font-weight:600}.sz{font-size:.78rem;color:#8590a6;white-space:nowrap}
.act{display:flex;gap:6px}.del{color:#f27285;border-color:#442730;padding:4px 8px;font-size:.76rem}
.dl{padding:4px 8px;font-size:.76rem}
</style></head><body><div class="wrap">
<div class="hdr"><h1>DS Y Wi-Fi Drop</h1><span class="pill" id="cwd">/</span></div>
<div class="bar">
<button onclick="go('/')">Root</button>
<button onclick="go('/roms')">/roms</button>
<button onclick="go('/_pico/tools')">/_pico/tools</button>
<button onclick="go('/_pico/backups')">/_pico/backups</button>
<button onclick="mk()">+ Folder</button>
</div>
<div class="drop" id="drop" onclick="fi.click()">
<div><b>Drop files here</b> or tap to upload to <code id="updir">/roms</code></div>
<input id="fi" type="file" multiple style="display:none">
<div class="prog" id="pb"><div id="pbf"></div></div>
<div class="st" id="st">Ready — select ROMs, .sav, or .nds tools</div>
</div>
<div class="card" id="list"><div class="row">Loading...</div></div>
</div><script>
let dir='/roms';
const $=id=>document.getElementById(id);
const fmt=b=>b>=1048576?(b/1048576).toFixed(1)+' MB':b>=1024?(b/1024).toFixed(1)+' KB':b+' B';
async function go(d){
  dir=d||'/';$('cwd').textContent=dir;$('updir').textContent=dir;
  const r=await fetch('/api/list?dir='+encodeURIComponent(dir));
  const j=await r.json();let h='';
  if(dir!=='/'){const p=dir.split('/').slice(0,-1).join('/')||'/';h+=`<div class="row"><span class="nm dir" onclick="go('${p.replace(/'/g,"\\'")}')">.. (Up)</span></div>`;}
  if(!j.entries.length)h+='<div class="row"><span class="sz">Empty folder</span></div>';
  for(const e of j.entries){
    const fp=(dir==='/'?'':dir)+'/'+e.name;
    const esc=fp.replace(/'/g,"\\'").replace(/"/g,'&quot;');
    const nm=e.name.replace(/</g,'&lt;');
    const lo=fp.toLowerCase();
    if(e.dir){
      const prot=lo==='/roms'||lo==='/_pico'||lo==='/_pico/tools';
      h+=`<div class="row"><span class="nm dir" onclick="go('${esc}')">📁 ${nm}</span><span class="sz">DIR</span><div class="act">${prot?'':`<button class="del" onclick="rm('${esc}',true)">Del</button>`}</div></div>`;
    }
    else{
      const fprot=lo==='/_picoboot.nds';
      h+=`<div class="row"><span class="nm">📄 ${nm}</span><span class="sz">${fmt(e.size)}</span><div class="act"><a class="btn dl" href="/api/download?path=${encodeURIComponent(fp)}">Get</a>${fprot?'':`<button class="del" onclick="rm('${esc}',false)">Del</button>`}</div></div>`;
    }
  }
  $('list').innerHTML=h;
}
async function upFiles(files){
  for(const f of files){
    $('pb').style.display='block';$('pbf').style.width='0%';$('st').textContent='Uploading '+f.name+' ('+fmt(f.size)+')...';
    await new Promise((res,rej)=>{
      const x=new XMLHttpRequest();
      x.open('POST','/api/upload?dir='+encodeURIComponent(dir)+'&name='+encodeURIComponent(f.name));
      x.upload.onprogress=e=>{if(e.lengthComputable){const p=Math.round(e.loaded*100/e.total);$('pbf').style.width=p+'%';$('st').textContent=`Uploading ${f.name} — ${p}%`;}};
      x.onload=()=>x.status===200?res():rej(x.responseText);
      x.onerror=()=>rej('Network error');
      x.send(f);
    }).catch(err=>{$('st').textContent='Error: '+err;});
  }
  $('st').textContent='Upload complete!';setTimeout(()=>{$('pb').style.display='none';},1200);go(dir);
}
async function rm(p,isDir){
  const msg=isDir?('Delete folder '+p+' and ALL files inside?'):('Delete '+p+'?');
  if(!confirm(msg))return;
  $('st').textContent='Deleting '+p+'...';
  const r=await fetch('/api/delete?path='+encodeURIComponent(p),{method:'POST'});
  if(!r.ok){$('st').textContent='Delete blocked or failed: '+p;}else{$('st').textContent='Deleted '+p;}
  go(dir);
}
async function mk(){const n=prompt('New folder name:');if(!n)return;const p=(dir==='/'?'':dir)+'/'+n.trim();await fetch('/api/mkdir?path='+encodeURIComponent(p),{method:'POST'});go(dir);}
$('fi').onchange=e=>{if(e.target.files.length)upFiles(e.target.files);e.target.value='';};
const dr=$('drop');dr.ondragover=e=>{e.preventDefault();dr.classList.add('over');};
dr.ondragleave=()=>dr.classList.remove('over');
dr.ondrop=e=>{e.preventDefault();dr.classList.remove('over');if(e.dataTransfer.files.length)upFiles(e.dataTransfer.files);};
go('/roms');
</script></body></html>)HTML";

        std::string JsonEscape(const std::string& s)
        {
            std::string out;
            out.reserve(s.size() + 8);
            for (char c : s)
            {
                if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back(c); }
                else if (static_cast<unsigned char>(c) >= 0x20) out.push_back(c);
            }
            return out;
        }

        std::string GetQueryParam(const std::string& query, const char* key)
        {
            std::string k = std::string(key) + "=";
            size_t pos = 0;
            while (pos < query.size())
            {
                size_t amp = query.find('&', pos);
                std::string part = (amp == std::string::npos) ? query.substr(pos) : query.substr(pos, amp - pos);
                if (part.rfind(k, 0) == 0)
                    return UrlDecode(part.substr(k.size()), true);
                if (amp == std::string::npos) break;
                pos = amp + 1;
            }
            return "";
        }

        void SetNonBlocking(int fd, bool nb)
        {
            unsigned long val = nb ? 1UL : 0UL;
            ioctl(fd, FIONBIO, &val);
        }

        int RecvWithTimeout(int fd, void* buf, size_t len, int timeoutMs)
        {
            fd_set rset;
            FD_ZERO(&rset);
            FD_SET(fd, &rset);
            struct timeval tv{};
            tv.tv_sec = timeoutMs / 1000;
            tv.tv_usec = (timeoutMs % 1000) * 1000;
            int r = select(fd + 1, &rset, nullptr, nullptr, &tv);
            if (r <= 0) return r;
            return recv(fd, buf, len, 0);
        }
        bool IsProtectedPath(const std::string& clean)
        {
            std::string lo = clean;
            for (char& c : lo) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return lo == "/" || lo == "/roms" || lo == "/_pico" || lo == "/_pico/tools" || lo == "/_picoboot.nds";
        }

        // Safely removes a file or directory tree without holding nested DIR handles open on libfat
        bool RemoveRecursive(const std::string& fullPath, int depth)
        {
            if (depth > 8) return false;
            struct stat st{};
            if (stat(fullPath.c_str(), &st) != 0) return false;

            if (!S_ISDIR(st.st_mode))
            {
                cothread_yield();
                return unlink(fullPath.c_str()) == 0;
            }

            std::vector<std::string> subDirs;
            std::vector<std::string> files;
            DIR* d = opendir(fullPath.c_str());
            if (!d) return false;
            while (dirent* ent = readdir(d))
            {
                const char* n = ent->d_name;
                if (std::strcmp(n, ".") == 0 || std::strcmp(n, "..") == 0) continue;
                std::string child = (fullPath.back() == '/') ? (fullPath + n) : (fullPath + "/" + n);
                struct stat cst{};
                if (stat(child.c_str(), &cst) == 0 && S_ISDIR(cst.st_mode))
                    subDirs.push_back(child);
                else
                    files.push_back(child);
            }
            closedir(d);

            for (const auto& f : files)
            {
                cothread_yield();
                if (unlink(f.c_str()) != 0) return false;
            }
            for (const auto& sub : subDirs)
            {
                if (!RemoveRecursive(sub, depth + 1)) return false;
            }
            cothread_yield();
            return rmdir(fullPath.c_str()) == 0;
        }
    }

    bool HttpFileServer::Start(uint16_t port)
    {
        Stop();
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0)
        {
            _lastEvent = "Socket creation failed";
            return false;
        }

        int yes = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

        struct sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = INADDR_ANY;
        addr.sin_port = htons(port);

        if (bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0)
        {
            closesocket(fd);
            _lastEvent = "Bind port 80 failed";
            return false;
        }

        if (listen(fd, 4) < 0)
        {
            closesocket(fd);
            _lastEvent = "Listen failed";
            return false;
        }

        SetNonBlocking(fd, true);
        _listenFd = fd;
        _port = port;
        _lastEvent = "Waiting for browser...";
        return true;
    }

    void HttpFileServer::Stop()
    {
        if (_listenFd >= 0)
        {
            closesocket(_listenFd);
            _listenFd = -1;
        }
    }

    void HttpFileServer::SendAll(int fd, const void* data, size_t len)
    {
        const uint8_t* p = static_cast<const uint8_t*>(data);
        size_t sent = 0;
        int retries = 0;
        while (sent < len)
        {
            int n = send(fd, p + sent, len - sent, 0);
            if (n > 0)
            {
                sent += static_cast<size_t>(n);
                retries = 0;
            }
            else if (n < 0 && retries < 200)
            {
                cothread_yield();
                fd_set wset;
                FD_ZERO(&wset);
                FD_SET(fd, &wset);
                struct timeval tv{0, 20000};
                select(fd + 1, nullptr, &wset, nullptr, &tv);
                ++retries;
            }
            else
            {
                break;
            }
        }
    }

    void HttpFileServer::SendTextResponse(int fd, int code, const char* status, const char* contentType, const std::string& body)
    {
        char hdr[256];
        int n = std::snprintf(
            hdr, sizeof(hdr),
            "HTTP/1.1 %d %s\r\n"
            "Content-Type: %s\r\n"
            "Content-Length: %lu\r\n"
            "Connection: close\r\n"
            "Cache-Control: no-store\r\n\r\n",
            code, status, contentType, static_cast<unsigned long>(body.size()));
        SendAll(fd, hdr, static_cast<size_t>(n));
        if (!body.empty()) SendAll(fd, body.data(), body.size());
    }

    void HttpFileServer::Poll(DropProgressCb onProgress)
    {
        if (_listenFd < 0) return;

        fd_set rset;
        FD_ZERO(&rset);
        FD_SET(_listenFd, &rset);
        struct timeval tv{0, 0};

        if (select(_listenFd + 1, &rset, nullptr, nullptr, &tv) <= 0)
            return;

        struct sockaddr_in cli{};
        socklen_t cliLen = sizeof(cli);
        int cfd = accept(_listenFd, reinterpret_cast<struct sockaddr*>(&cli), &cliLen);
        if (cfd < 0) return;

        HandleClient(cfd, onProgress);
        closesocket(cfd);
    }

    void HttpFileServer::HandleClient(int fd, DropProgressCb onProgress)
    {
        std::vector<uint8_t> reqBuf;
        reqBuf.reserve(2048);
        uint8_t tmp[1024];
        size_t hdrEnd = std::string::npos;

        // Read HTTP headers (max 8 KB)
        for (int tries = 0; tries < 20 && reqBuf.size() < 8192; ++tries)
        {
            int n = RecvWithTimeout(fd, tmp, sizeof(tmp), 400);
            if (n <= 0) break;
            reqBuf.insert(reqBuf.end(), tmp, tmp + n);

            // Search for \r\n\r\n
            if (reqBuf.size() >= 4)
            {
                for (size_t i = 0; i + 3 < reqBuf.size(); ++i)
                {
                    if (reqBuf[i] == '\r' && reqBuf[i + 1] == '\n' &&
                        reqBuf[i + 2] == '\r' && reqBuf[i + 3] == '\n')
                    {
                        hdrEnd = i + 4;
                        break;
                    }
                }
            }
            if (hdrEnd != std::string::npos) break;
        }

        if (hdrEnd == std::string::npos) return;

        std::string hdrStr(reinterpret_cast<const char*>(reqBuf.data()), hdrEnd);
        size_t lineEnd = hdrStr.find("\r\n");
        if (lineEnd == std::string::npos) return;

        std::string reqLine = hdrStr.substr(0, lineEnd);
        size_t sp1 = reqLine.find(' ');
        size_t sp2 = (sp1 != std::string::npos) ? reqLine.find(' ', sp1 + 1) : std::string::npos;
        if (sp1 == std::string::npos || sp2 == std::string::npos) return;

        std::string method = reqLine.substr(0, sp1);
        std::string target = reqLine.substr(sp1 + 1, sp2 - sp1 - 1);
        std::string path = target;
        std::string query;
        size_t qPos = target.find('?');
        if (qPos != std::string::npos)
        {
            path = target.substr(0, qPos);
            query = target.substr(qPos + 1);
        }

        // Parse Content-Length (case-insensitive)
        uint64_t contentLen = 0;
        {
            std::string lower = hdrStr;
            for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            size_t cl = lower.find("content-length:");
            if (cl != std::string::npos)
            {
                const char* p = hdrStr.c_str() + cl + 15;
                while (*p == ' ' || *p == '\t') ++p;
                contentLen = std::strtoull(p, nullptr, 10);
            }
        }

        if (method == "GET" && (path == "/" || path == "/index.html"))
        {
            SendTextResponse(fd, 200, "OK", "text/html; charset=utf-8", kWebUiHtml);
            _lastEvent = "Browser connected";
        }
        else if (method == "GET" && path == "/api/list")
        {
            HandleList(fd, GetQueryParam(query, "dir"));
        }
        else if (method == "GET" && path == "/api/download")
        {
            HandleDownload(fd, GetQueryParam(query, "path"), onProgress);
        }
        else if (method == "POST" && path == "/api/upload")
        {
            const uint8_t* pre = (reqBuf.size() > hdrEnd) ? (reqBuf.data() + hdrEnd) : nullptr;
            size_t preLen = (reqBuf.size() > hdrEnd) ? (reqBuf.size() - hdrEnd) : 0;
            HandleUpload(fd, GetQueryParam(query, "dir"), GetQueryParam(query, "name"),
                         contentLen, pre, preLen, onProgress);
        }
        else if (method == "POST" && path == "/api/delete")
        {
            HandleDelete(fd, GetQueryParam(query, "path"));
        }
        else if (method == "POST" && path == "/api/mkdir")
        {
            HandleMkdir(fd, GetQueryParam(query, "path"));
        }
        else
        {
            SendTextResponse(fd, 404, "Not Found", "text/plain", "Not Found");
        }
    }

    void HttpFileServer::HandleList(int fd, const std::string& dirParam)
    {
        std::string clean;
        if (!SanitizeRelPath(dirParam.empty() ? "/" : dirParam, clean))
        {
            SendTextResponse(fd, 400, "Bad Request", "application/json", "{\"error\":\"invalid path\"}");
            return;
        }

        std::string fullDir = SdStorage::ResolvePath(clean);
        if (!SdStorage::DirExists(fullDir) && clean != "/")
        {
            clean = "/";
            fullDir = SdStorage::ResolvePath("/");
        }

        struct Entry { std::string name; bool isDir; uint32_t size; };
        std::vector<Entry> entries;

        DIR* d = opendir(fullDir.c_str());
        if (d)
        {
            while (dirent* ent = readdir(d))
            {
                if (ent->d_name[0] == '.' &&
                    (ent->d_name[1] == '\0' || (ent->d_name[1] == '.' && ent->d_name[2] == '\0')))
                    continue;
                std::string name = ent->d_name;
                std::string child = (fullDir.back() == '/') ? (fullDir + name) : (fullDir + "/" + name);
                struct stat st{};
                bool isDir = false;
                uint32_t sz = 0;
                if (stat(child.c_str(), &st) == 0)
                {
                    isDir = S_ISDIR(st.st_mode);
                    sz = isDir ? 0 : static_cast<uint32_t>(st.st_size);
                }
                entries.push_back({name, isDir, sz});
            }
            closedir(d);
        }

        std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
            if (a.isDir != b.isDir) return a.isDir > b.isDir;
            return a.name < b.name;
        });

        std::string json = "{\"dir\":\"" + JsonEscape(clean) + "\",\"entries\":[";
        for (size_t i = 0; i < entries.size(); ++i)
        {
            if (i > 0) json += ",";
            char num[32];
            std::snprintf(num, sizeof(num), "%lu", static_cast<unsigned long>(entries[i].size));
            json += "{\"name\":\"" + JsonEscape(entries[i].name) + "\",\"dir\":" +
                    (entries[i].isDir ? "true" : "false") + ",\"size\":" + num + "}";
        }
        json += "]}";
        SendTextResponse(fd, 200, "OK", "application/json", json);
    }

    void HttpFileServer::HandleDownload(int fd, const std::string& pathParam, DropProgressCb onProgress)
    {
        std::string clean;
        if (!SanitizeRelPath(pathParam, clean) || clean == "/")
        {
            SendTextResponse(fd, 400, "Bad Request", "text/plain", "Bad path");
            return;
        }
        std::string full = SdStorage::ResolvePath(clean);
        uint32_t sz = 0;
        if (!SdStorage::FileExists(full, &sz))
        {
            SendTextResponse(fd, 404, "Not Found", "text/plain", "Not Found");
            return;
        }

        FILE* f = std::fopen(full.c_str(), "rb");
        if (!f)
        {
            SendTextResponse(fd, 500, "Error", "text/plain", "Open failed");
            return;
        }

        size_t sl = clean.find_last_of('/');
        std::string fname = (sl != std::string::npos) ? clean.substr(sl + 1) : clean;

        char hdr[384];
        int hn = std::snprintf(
            hdr, sizeof(hdr),
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: application/octet-stream\r\n"
            "Content-Disposition: attachment; filename=\"%s\"\r\n"
            "Content-Length: %lu\r\n"
            "Connection: close\r\n\r\n",
            fname.c_str(), static_cast<unsigned long>(sz));
        SendAll(fd, hdr, static_cast<size_t>(hn));

        static uint8_t buf[8192];
        uint64_t sent = 0;
        uint64_t lastCb = 0;
        while (true)
        {
            size_t n = std::fread(buf, 1, sizeof(buf), f);
            if (n == 0) break;
            SendAll(fd, buf, n);
            sent += n;
            if (onProgress && (sent - lastCb >= 32768 || sent >= sz))
            {
                lastCb = sent;
                DropTransferState st{true, false, fname, sent, sz};
                if (!onProgress(st)) break;
            }
        }
        std::fclose(f);
        ++_downloads;
        _lastEvent = "Sent " + fname + " (" + FormatBytes(sent) + ")";
        if (onProgress) onProgress(DropTransferState{false, false, "", 0, 0});
    }

    void HttpFileServer::HandleUpload(int fd, const std::string& dirParam, const std::string& nameParam,
                                      uint64_t contentLen, const uint8_t* preRead, size_t preReadLen,
                                      DropProgressCb onProgress)
    {
        std::string cleanDir;
        if (!SanitizeRelPath(dirParam.empty() ? "/roms" : dirParam, cleanDir) || nameParam.empty())
        {
            SendTextResponse(fd, 400, "Bad Request", "text/plain", "Invalid target");
            return;
        }

        // Strip any directory components from uploaded filename
        std::string fname = nameParam;
        size_t sl = fname.find_last_of("/\\");
        if (sl != std::string::npos) fname = fname.substr(sl + 1);
        if (fname.empty() || fname == "." || fname == "..")
        {
            SendTextResponse(fd, 400, "Bad Request", "text/plain", "Invalid filename");
            return;
        }

        std::string relDest = (cleanDir == "/") ? ("/" + fname) : (cleanDir + "/" + fname);
        std::string destPath = SdStorage::ResolvePath(relDest);
        std::string tmpPath  = destPath + ".tmp";
        SdStorage::EnsureParentDirs(destPath);
        unlink(tmpPath.c_str());

        FILE* f = std::fopen(tmpPath.c_str(), "wb");
        if (!f)
        {
            SendTextResponse(fd, 500, "Error", "text/plain", "Cannot open SD file");
            return;
        }
        static char stdioBuf[16384];
        std::setvbuf(f, stdioBuf, _IOFBF, sizeof(stdioBuf));

        uint64_t received = 0;
        uint64_t lastCb = 0;
        bool ok = true;

        if (preRead && preReadLen > 0)
        {
            size_t take = (contentLen > 0 && preReadLen > contentLen)
                              ? static_cast<size_t>(contentLen)
                              : preReadLen;
            if (std::fwrite(preRead, 1, take, f) != take) ok = false;
            received += take;
        }

        static uint8_t rxBuf[8192];
        while (ok && received < contentLen)
        {
            size_t want = sizeof(rxBuf);
            if (contentLen - received < want) want = static_cast<size_t>(contentLen - received);
            int n = RecvWithTimeout(fd, rxBuf, want, 8000);
            if (n <= 0) { ok = false; break; }
            if (std::fwrite(rxBuf, 1, static_cast<size_t>(n), f) != static_cast<size_t>(n))
            {
                ok = false;
                break;
            }
            received += static_cast<uint64_t>(n);

            if (onProgress && (received - lastCb >= 32768 || received >= contentLen))
            {
                lastCb = received;
                DropTransferState st{true, true, fname, received, contentLen};
                if (!onProgress(st)) { ok = false; break; }
            }
        }

        std::fflush(f);
        std::fclose(f);

        if (onProgress) onProgress(DropTransferState{false, true, "", 0, 0});

        if (!ok || received < contentLen)
        {
            unlink(tmpPath.c_str());
            _lastEvent = "Upload failed: " + fname;
            SendTextResponse(fd, 500, "Error", "text/plain", "Upload incomplete");
            return;
        }

        if (!SdStorage::ReplaceFileAtomic(tmpPath, destPath))
        {
            unlink(tmpPath.c_str());
            _lastEvent = "Write failed: " + fname;
            SendTextResponse(fd, 500, "Error", "text/plain", "Save failed");
            return;
        }

        ++_uploads;
        _lastEvent = "Saved " + fname + " (" + FormatBytes(received) + ")";
        char resp[64];
        std::snprintf(resp, sizeof(resp), "{\"ok\":true,\"size\":%lu}", static_cast<unsigned long>(received));
        SendTextResponse(fd, 200, "OK", "application/json", resp);
    }

    void HttpFileServer::HandleDelete(int fd, const std::string& pathParam)
    {
        std::string clean;
        if (!SanitizeRelPath(pathParam, clean) || clean == "/")
        {
            SendTextResponse(fd, 400, "Bad Request", "text/plain", "Bad path");
            return;
        }
        if (IsProtectedPath(clean))
        {
            SendTextResponse(fd, 403, "Forbidden", "application/json", "{\"ok\":false,\"error\":\"protected\"}");
            return;
        }
        std::string full = SdStorage::ResolvePath(clean);
        if (RemoveRecursive(full, 0))
        {
            _lastEvent = "Deleted " + clean;
            SendTextResponse(fd, 200, "OK", "application/json", "{\"ok\":true}");
        }
        else
        {
            SendTextResponse(fd, 500, "Error", "application/json", "{\"ok\":false}");
        }
    }

    void HttpFileServer::HandleMkdir(int fd, const std::string& pathParam)
    {
        std::string clean;
        if (!SanitizeRelPath(pathParam, clean) || clean == "/")
        {
            SendTextResponse(fd, 400, "Bad Request", "text/plain", "Bad path");
            return;
        }
        SdStorage::EnsureDir(SdStorage::ResolvePath(clean));
        _lastEvent = "Created " + clean;
        SendTextResponse(fd, 200, "OK", "application/json", "{\"ok\":true}");
    }
}
