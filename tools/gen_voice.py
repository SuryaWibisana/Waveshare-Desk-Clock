import subprocess, os, struct, sys
M="/home/claude/voice/en-us-lessac-medium.onnx"; D="/home/claude/voice/clips"
ones="zero one two three four five six seven eight nine ten eleven twelve thirteen fourteen fifteen sixteen seventeen eighteen nineteen twenty".split()
nums={i:ones[i] for i in range(21)}
for i in (21,22,23): nums[i]="twenty-"+ones[i-20]
for i,w in ((25,"twenty-five"),(30,"thirty"),(35,"thirty-five"),(40,"forty"),(45,"forty-five"),(50,"fifty"),(55,"fifty-five")): nums[i]=w
clips=[("IT_IS","It's"),("OCLOCK","o'clock"),("HUNDRED","hundred"),("AM","A M"),("PM","P M"),("OH","oh")]
clips+= [("N%d"%k, w) for k,w in sorted(nums.items())]
# spoken weather (appended: earlier clip numbers stay the same)
clips+= [("W_DEGREES","degrees"),("W_MINUS","minus"),("W_CLEAR","clear sky"),("W_PARTLY","partly cloudy"),
         ("W_CLOUDY","cloudy"),("W_FOG","foggy"),("W_DRIZZLE","drizzle"),("W_RAIN","rain"),
         ("W_HEAVY_RAIN","heavy rain"),("W_SNOW","snow"),("W_SHOWERS","showers"),
         ("W_STORM","thunderstorms"),("W_FREEZING","freezing rain"),("W_RAIN_SOON","rain expected soon")]
blob=b""; idx=[]
for name,text in clips:
    wav=f"{D}/{name}.wav"; raw=f"{D}/{name}.raw"
    subprocess.run([ "/tmp/ttsenv/bin/piper","-m",M,"-f",wav],input=(text+".").encode(),check=True,capture_output=True)
    # trim leading/trailing silence, normalise, 16k mono s16le
    subprocess.run(["ffmpeg","-y","-loglevel","error","-i",wav,"-af",
      "silenceremove=start_periods=1:start_threshold=-45dB:start_silence=0.02,areverse,silenceremove=start_periods=1:start_threshold=-45dB:start_silence=0.04,areverse,loudnorm=I=-16:TP=-1.5",
      "-ar","16000","-ac","1","-f","s16le",raw],check=True)
    data=open(raw,"rb").read()
    if len(data)%2: data+=b"\0"
    idx.append((name,len(blob),len(data))); blob+=data
open("/home/claude/voice/voice.pcm","wb").write(blob)
with open("/home/claude/voice/voice_clips.h","w") as f:
    f.write("#pragma once\n/* Generated: Piper TTS (en_US lessac medium), 16 kHz mono s16le */\n#include <stdint.h>\n\n")
    f.write("typedef enum {\n"+"".join(f"    CLIP_{n},\n" for n,_,_ in idx)+"    CLIP_COUNT\n} voice_clip_t;\n\n")
    f.write("static const struct { uint32_t off, len; } voice_clip_tab[CLIP_COUNT] = {\n"+"".join(f"    {{ {o:7d}, {l:6d} }},  /* {n} */\n" for n,o,l in idx)+"};\n")
print(len(idx),"clips", len(blob)//1024,"KB")
for n,o,l in idx: print(n, round(l/32000,2))
