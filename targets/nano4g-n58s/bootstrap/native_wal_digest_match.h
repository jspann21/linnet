/* Single native OS storage owner, including its nested raw callbacks. A
 * lookup only verifies a supplied digest. Sealing always computes fresh SHA.
 * No callback runs inside these helpers. The private copies live in CPU BSS. */
typedef uint32_t wal_compare_word __attribute__((__may_alias__));
struct wal_digest_tag {
    uint32_t bytes,bytes_inverse;
    uint8_t digest[32],inverse[32];
};
static struct {
    struct {
        struct wal_digest_tag tag;
        uint8_t bytes[4096],inverse[4096];
    } page[32];
    struct wal_digest_tag frame_tag,batch_tag,snapshot_tag;
    uint8_t frame[68],frame_inverse[68];
    uint8_t batch[8*4096],batch_inverse[8*4096];
    uint8_t snapshot[LN_N58_WAL_SNAPSHOT_MAX],snapshot_inverse[LN_N58_WAL_SNAPSHOT_MAX];
    struct wal_digest_tag encoded_tag,pins_tag,view_tag;
    uint8_t encoded[4352],encoded_inverse[4352];
    uint8_t pins[sizeof(struct ln_n58_recovery_pins)],pins_inverse[sizeof(struct ln_n58_recovery_pins)];
    uint8_t view[sizeof(struct ln_n58_wal_baseline_work)],view_inverse[sizeof(struct ln_n58_wal_baseline_work)];
    uint8_t index[1024+LN_N58_WAL_DATA_SLOTS*sizeof(struct ln_n58_wal_data_entry)];
    uint8_t index_inverse[1024+LN_N58_WAL_DATA_SLOTS*sizeof(struct ln_n58_wal_data_entry)];
    struct wal_digest_tag index_leaf[(LN_N58_WAL_DATA_SLOTS*sizeof(struct ln_n58_wal_data_entry)+4095u)/4096u];
    uint8_t staging[4096],next_page[8];
} wal_digest_cache __attribute__((aligned(32)));

static bool matches_copies_body(const uint8_t *p,unsigned n,const uint8_t *saved,const uint8_t *inverse){
    unsigned i=0;
    if(!(((uintptr_t)p|(uintptr_t)saved|(uintptr_t)inverse)&3u)){
#if defined(__arm__) && !defined(__thumb__)
        /* Three aligned streams, exact comparison of every word. Burst loads
         * also bound uncached readback accesses to the supplied frame. */
        if(n>=16u){
            n-=16u;
            /* Equal CMP leaves carry set. A word plus its complement plus
             * carry is exactly 2^32, setting both zero and carry again. */
            __asm__ volatile(
                "1: ldmia %[live]!, {r4-r7}\n"
                "ldmia %[copy]!, {r8-r10,r12}\n"
                "cmp r4,r8\ncmpeq r5,r9\ncmpeq r6,r10\ncmpeq r7,r12\nbne 2f\n"
                "ldmia %[inverse]!, {r8-r10,r12}\n"
                "adcs r8,r4,r8\nadcseq r9,r5,r9\nadcseq r10,r6,r10\nadcseq r12,r7,r12\nbne 2f\n"
                "subs %[bytes],%[bytes],#16\nbhs 1b\nadd %[bytes],%[bytes],#16\nb 3f\n"
                "2: mvn %[bytes],#0\n3:"
                : [live] "+&r"(p),[copy] "+&r"(saved),[inverse] "+&r"(inverse),[bytes] "+&r"(n)
                : : "r4","r5","r6","r7","r8","r9","r10","r12","cc","memory");
            if(n==UINT32_MAX)return false;
        }
#endif
        for(;i+4u<=n;i+=4u){
            uint32_t v=*(const wal_compare_word *)(p+i);
            if(v!=*(const wal_compare_word *)(saved+i)||~v!=*(const wal_compare_word *)(inverse+i))return false;
        }
    }
    for(;i<n;i++)if(p[i]!=saved[i]||(uint8_t)(p[i]^inverse[i])!=255u)return false;
    return true;
}
static bool tag_matches(const struct wal_digest_tag *tag,unsigned n,const uint8_t expected[32]){
    return tag->bytes==n&&tag->bytes_inverse==~n&&
        matches_copies_body(expected,32,tag->digest,tag->inverse);
}
static bool matches_copies(const uint8_t *p,unsigned n,const uint8_t *saved,const uint8_t *inverse){
    uint32_t started=ln_time_us();bool result=matches_copies_body(p,n,saved,inverse);
    ln_n58_storage_time_add(&ln_n58_witness_compare_time,started);return result;
}
struct wal_witness { struct wal_digest_tag *tag;uint8_t *bytes,*inverse; };
static struct wal_witness witness_for(unsigned n,const uint8_t sha[32]){
    if(n==sizeof(wal_digest_cache.frame))return (struct wal_witness){&wal_digest_cache.frame_tag,wal_digest_cache.frame,wal_digest_cache.frame_inverse};
    if(n<=4096u){
        /* A HEAD, grant and lease can share low SHA bits. Give each set four
         * ways, and verify the full tag before selecting a retained entry. */
        unsigned home=sha[0]&31u,set=home&7u,slot=32u;
        for(unsigned way=0;way<4;way++){
            unsigned i=(home+8u*way)&31u;
            const struct wal_digest_tag *tag=&wal_digest_cache.page[i].tag;
            if(tag_matches(tag,n,sha)){slot=i;break;}
            if(slot==32u&&!tag->bytes)slot=i;
        }
        if(slot==32u)slot=set+8u*(wal_digest_cache.next_page[set]++&3u);
        return (struct wal_witness){&wal_digest_cache.page[slot].tag,wal_digest_cache.page[slot].bytes,wal_digest_cache.page[slot].inverse};
    }
    if(n==sizeof(wal_digest_cache.pins))return (struct wal_witness){&wal_digest_cache.pins_tag,wal_digest_cache.pins,wal_digest_cache.pins_inverse};
    if(n==sizeof(wal_digest_cache.view))return (struct wal_witness){&wal_digest_cache.view_tag,wal_digest_cache.view,wal_digest_cache.view_inverse};
    if(n==4224u||n==4314u)return (struct wal_witness){&wal_digest_cache.encoded_tag,wal_digest_cache.encoded,wal_digest_cache.encoded_inverse};
    if(n<=sizeof(wal_digest_cache.batch))return (struct wal_witness){&wal_digest_cache.batch_tag,wal_digest_cache.batch,wal_digest_cache.batch_inverse};
    return (struct wal_witness){&wal_digest_cache.snapshot_tag,wal_digest_cache.snapshot,wal_digest_cache.snapshot_inverse};
}
static void save_bytes_body(const uint8_t *p,unsigned n,uint8_t *saved,uint8_t *inverse){
    unsigned i=0;
    if(!(((uintptr_t)p|(uintptr_t)saved|(uintptr_t)inverse)&3u)){
        for(;i+4<=n;i+=4){
            uint32_t v=*(const wal_compare_word *)(p+i);
            *(wal_compare_word *)(saved+i)=v;*(wal_compare_word *)(inverse+i)=~v;
        }
    }
    for(;i<n;i++){uint8_t v=p[i];saved[i]=v;inverse[i]=(uint8_t)~v;}
}
static void save_bytes(const uint8_t *p,unsigned n,uint8_t *saved,uint8_t *inverse){
    uint32_t started=ln_time_us();save_bytes_body(p,n,saved,inverse);
    ln_n58_storage_time_add(&ln_n58_witness_save_time,started);
}
static void admit_tag(struct wal_digest_tag *tag,unsigned n,const uint8_t sha[32]){
    for(unsigned i=0;i<32;i++){tag->digest[i]=sha[i];tag->inverse[i]=(uint8_t)~sha[i];}
    tag->bytes_inverse=~n;tag->bytes=n;
}
static bool outside_cache(const void *p,unsigned size){
    return separate(p,size,&wal_digest_cache,sizeof(wal_digest_cache));
}
static bool matches_digest(const void *p,unsigned n,const uint8_t expected[32]){
    uint8_t calculated[32];
    /* Large whole-page runs only need the aggregate hash at publication and
     * adoption. Keep the independent BASE witness across those two checks. */
    bool large_run=n>sizeof(wal_digest_cache.batch)&&n<=LN_N58_WAL_RUN_PAGES*4096u&&!(n%4096u);
    if((n<256u&&n!=sizeof(wal_digest_cache.frame))||large_run||n>sizeof(wal_digest_cache.snapshot)||!outside_cache(p,n)||!outside_cache(expected,32)){
        digest(p,n,calculated);return equal(calculated,expected,32);
    }
    struct wal_witness w=witness_for(n,expected);
    if(tag_matches(w.tag,n,expected)&&matches_copies(p,n,w.bytes,w.inverse))return true;
    w.tag->bytes=0;save_bytes(p,n,w.bytes,w.inverse);digest(w.bytes,n,calculated);
    if(!equal(calculated,expected,32)||!matches_copies(p,n,w.bytes,w.inverse))return false;
    admit_tag(w.tag,n,calculated);return true;
}
void ln_n58_wal_encoded_digest(const uint8_t *p,unsigned n,uint8_t out[32]){
    const struct wal_digest_tag *tag=&wal_digest_cache.encoded_tag;
    if((n==4224u||n==4314u)&&outside_cache(p,n)&&outside_cache(out,32)&&separate(p,n,out,32)&&
       tag_matches(tag,n,tag->digest)&&matches_copies(p,n,wal_digest_cache.encoded,wal_digest_cache.encoded_inverse)){
        __builtin_memcpy(out,tag->digest,32);return;
    }
    ln_n58_wal_seal(p,n,out);
}
bool ln_n58_wal_matches(const void *p,unsigned n,const uint8_t expected[32]){
    return matches_digest(p,n,expected);
}
void ln_n58_wal_seal(const void *input,unsigned n,uint8_t out[32]){
    if((n<256u&&n!=sizeof(wal_digest_cache.frame))||n>sizeof(wal_digest_cache.batch)||!outside_cache(input,n)||!outside_cache(out,32)||!separate(input,n,out,32)){
        digest(input,n,out);return;
    }
    if(n==sizeof(wal_digest_cache.frame)||n>sizeof(wal_digest_cache.staging)){
        /* Frame bindings and larger records have dedicated slots. Hash their private
         * copy directly and publish the tag after checking the live bytes. */
        struct wal_witness w=witness_for(n,0);w.tag->bytes=0;save_bytes(input,n,w.bytes,w.inverse);
        digest(w.bytes,n,out);
        if(matches_copies(input,n,w.bytes,w.inverse))admit_tag(w.tag,n,out);
        return;
    }
    /* Select the content-addressed slot from a freshly hashed private image.
     * Seal only if both copies and the caller still match that image. */
    uint8_t *image=wal_digest_cache.staging;
    __builtin_memcpy(image,input,n);digest(image,n,out);
    struct wal_witness w=witness_for(n,out);w.tag->bytes=0;save_bytes(image,n,w.bytes,w.inverse);
    if(matches_copies(image,n,w.bytes,w.inverse)&&matches_copies(input,n,w.bytes,w.inverse))admit_tag(w.tag,n,out);
}
/* This digest is private to the mounted OS. Binding the ordered page hashes
 * lets an update change a few allocation entries without rehashing the other
 * units. Every reused leaf still checks both complete private byte witnesses. */
bool ln_n58_wal_index_digest(const void *header,unsigned hn,const void *entries,unsigned en,const uint8_t *expected,uint8_t *result){
    if(hn!=764u||!en||en>sizeof(wal_digest_cache.index)-1024u||(!expected)==(!result))return false;
    bool cache=outside_cache(header,hn)&&outside_cache(entries,en)&&outside_cache(expected?expected:result,32);
    struct ln_sha256 root;uint8_t calculated[32];
    ln_sha256_init(&root);ln_sha256_update(&root,header,hn);
    const uint8_t *live=entries;
    for(unsigned at=0;at<en;at+=4096u){
        unsigned bytes=en-at;if(bytes>4096u)bytes=4096u;
        struct wal_digest_tag *tag=wal_digest_cache.index_leaf+at/4096u;
        uint8_t *saved=wal_digest_cache.index+at,*inverse=wal_digest_cache.index_inverse+at;
        if(cache&&tag_matches(tag,bytes,tag->digest)&&matches_copies(live+at,bytes,saved,inverse)){
            ln_sha256_update(&root,tag->digest,32);
        }else{
            if(cache){
                tag->bytes=0;save_bytes(live+at,bytes,saved,inverse);digest(saved,bytes,calculated);
                if(!matches_copies(live+at,bytes,saved,inverse))return false;
                admit_tag(tag,bytes,calculated);
            }else digest(live+at,bytes,calculated);
            ln_sha256_update(&root,calculated,32);
        }
    }
    ln_sha256_finish(&root,calculated);
    if(expected)return equal(expected,calculated,32);
    __builtin_memcpy(result,calculated,32);return true;
}
