import java.io.*;
import java.nio.file.*;
import java.util.*;
import java.util.function.LongFunction;

public class JavaMap {
    // HashMap 随后还会做 h ^ (h >>> 16)。保留 JDK 自身的分桶路径。
    record Key(long bits) {
        public int hashCode() {
            long x = bits;
            x = (x ^ (x >>> 30)) * 0xbf58476d1ce4e5b9L;
            x = (x ^ (x >>> 27)) * 0x94d049bb133111ebL;
            x ^= x >>> 31;
            return (int)(x ^ (x >>> 32));
        }
    }
    static <K> void run(long[] keys, long[] queries, long wantHits, long wantSum,
                        int warm, int rounds, LongFunction<K> makeKey) {
        int initial = Math.toIntExact((4L * keys.length + 2) / 3);
        var map = new HashMap<K, Long>(initial, 0.75f);
        for (int i = 0; i < keys.length; i++) map.put(makeKey.apply(keys[i]), (long)i + 1);
        var input = new ArrayList<K>(queries.length);
        for (long k : queries) input.add(makeKey.apply(k)); // 在计时外创建查询对象
        for (int r = -warm; r < rounds; r++) {
            long hits = 0, sum = 0;
            long start = System.nanoTime();
            for (int i = 0; i < input.size(); i++) {
                Long value = map.get(input.get(i));
                if (value != null) { hits++; sum += value; }
            }
            long ns = System.nanoTime() - start;
            if (sum != wantSum || hits != wantHits) throw new AssertionError("incorrect lookup");
            // Java 公共 API 不披露实际桶数。这里记录构造请求，不当成实际容量。
            if (r >= 0) System.out.printf(Locale.ROOT, "%d,%.3f,%d,%d,%d%n",
                    r, (double)ns / queries.length, hits, sum, initial);
        }
    }
    public static void main(String[] args) throws IOException {
        try (var in = Files.newBufferedReader(Path.of(args[1]))) {
            var header = in.readLine().split(" ");
            if (!header[0].equals("SWISS1")) throw new IOException("bad trace");
            long[] keys = new long[Integer.parseInt(header[1])];
            long[] queries = new long[Integer.parseInt(header[2])];
            for (long[] array : new long[][] { keys, queries })
                for (int i = 0; i < array.length; i++) array[i] = Long.parseUnsignedLong(in.readLine(), 16);
            long hits = Long.parseLong(header[3]), sum = Long.parseLong(header[4]);
            int warm = Integer.parseInt(args[2]), rounds = Integer.parseInt(args[3]);
            switch (args[0]) {
                case "java-default" -> run(keys, queries, hits, sum, warm, rounds, Long::valueOf);
                case "java-mix32" -> run(keys, queries, hits, sum, warm, rounds, Key::new);
                default -> throw new IllegalArgumentException("unknown mode");
            }
        }
    }
}
