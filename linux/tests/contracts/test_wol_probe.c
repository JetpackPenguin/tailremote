#include "wol/tr_wol.h"
#include "util/tr_curl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);exit(1); } } while(0)
const tr_curl_api_t *tr_curl_get(void) { return NULL; }
size_t tr_curl_write_buf_cb(char *p,size_t s,size_t n,void *u) { (void)p;(void)s;(void)n;(void)u;return 0; }
bool tr_curl_probe_urls(tr_curl_probe_item_t *items,size_t count,const tr_curl_probe_opts_t *opts) {
    (void)opts;
    CHECK(count==100);
    for(size_t i=0;i<count;++i) {
        size_t n=(size_t)snprintf(items[i].body,sizeof(items[i].body),"{\"service\":\"tailremote\",\"name\":\"Relay\",\"lan\":[");
        for(int j=0;j<8;++j) n+=(size_t)snprintf(items[i].body+n,sizeof(items[i].body)-n,"%s{\"mac\":\"02:22:33:44:55:%02X\",\"subnet\":\"192.168.%d.0/24\"}",j?",":"",j,j);
        n+=(size_t)snprintf(items[i].body+n,sizeof(items[i].body)-n,"]}");
        items[i].body_len=n;items[i].http_code=200;items[i].ok=true;
    }
    return true;
}
int main(void) {
    char path[128];snprintf(path,sizeof(path),"/tmp/tr-wol-probe-%ld.json",(long)getpid());setenv("TAILREMOTE_WOL_CACHE_PATH",path,1);
    char dns[100][32];const char *names[100];
    for(int i=0;i<100;++i) {snprintf(dns[i],sizeof(dns[i]),"peer-%d.ts.net",i);names[i]=dns[i];}
    tr_wol_online_peer_t *peers=calloc(100,sizeof(*peers));CHECK(peers);
    size_t count=tr_wol_probe_online_peers_deadline(names,names,names,100,0,peers,100);
    CHECK(count==100 && strcmp(peers[80].dns,"peer-80.ts.net")==0 && peers[80].lan_count==8);
    CHECK(tr_wol_matches_subnet(peers[80].lans,peers[80].lan_count,"192.168.7.0/24",NULL));
    tr_wol_cached_peer_t *cache=NULL;size_t cached=tr_wol_cache_load_alloc(&cache);CHECK(cached==100);
    tr_wol_cached_peer_t found;CHECK(tr_wol_cache_find_query(cache,cached,"peer-80.ts.net",&found));CHECK(found.lan_count==8);
    tr_wol_online_free(peers,count);free(peers);tr_wol_cache_free(cache,cached);free(cache);unlink(path);
    char lock[140];snprintf(lock,sizeof(lock),"%s.lock",path);unlink(lock);puts("100 relay peers and eight LANs passed");return 0;
}
