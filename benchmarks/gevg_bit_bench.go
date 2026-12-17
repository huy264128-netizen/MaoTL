// This benchmark is built inside a checkout of github.com/gevg/bit.
package main

import (
	"fmt"
	"runtime"
	"sort"
	"time"

	"github.com/gevg/bit"
)

const rounds = 4
const queries = 65536

type random64 struct{ state uint64 }

func (r *random64) next() uint64 {
	r.state += 0x9e3779b97f4a7c15
	x := r.state
	x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9
	x = (x ^ (x >> 27)) * 0x94d049bb133111eb
	return x ^ (x >> 31)
}

func elapsed(start time.Time, count int) float64 {
	return float64(time.Since(start).Nanoseconds()) / float64(count)
}

type sample struct {
	ns       float64
	checksum uint64
}

func fenwickCases(n int) {
	random := random64{42}
	input := make([]int32, n)
	var total int32
	for i := range input {
		input[i] = int32(random.next() % 16)
		total += input[i]
	}
	positions := make([]int, queries)
	reads := make([]int, queries)
	keys := make([]int32, queries)
	for i := range positions {
		positions[i] = int(random.next() % uint64(n))
		reads[i] = int(random.next() % uint64(n))
		keys[i] = int32(random.next() % (uint64(total) + 1))
	}

	work := make([]int32, n)
	run := func() [5]sample {
		copy(work, input)
		var result [5]sample
		start := time.Now()
		tree := bit.From(work, true)
		result[0] = sample{elapsed(start, n), uint64(tree.Sum(n - 1))}
		if result[0].checksum != uint64(total) {
			panic("invalid total")
		}

		var sum uint64
		start = time.Now()
		for _, i := range positions {
			sum += uint64(tree.Sum(i))
		}
		result[1] = sample{elapsed(start, queries), sum}

		sum = 0
		start = time.Now()
		for _, key := range keys {
			index, _ := tree.SearchSum(key - 1)
			sum += uint64(index + 1)
		}
		result[2] = sample{elapsed(start, queries), sum}

		sum = 0
		start = time.Now()
		for _, key := range keys {
			index, _ := tree.SearchSum(key)
			sum += uint64(index + 1)
		}
		result[3] = sample{elapsed(start, queries), sum}

		sum = 0
		start = time.Now()
		for i, position := range positions {
			tree.Add(position, 1)
			sum += uint64(tree.Sum(reads[i]))
		}
		result[4] = sample{elapsed(start, queries), sum}
		runtime.KeepAlive(tree)
		return result
	}

	reference := run()
	var samples [5][rounds]float64
	for round := 0; round < rounds; round++ {
		for i, item := range run() {
			if item.checksum != reference[i].checksum {
				panic("unstable checksum")
			}
			samples[i][round] = item.ns
		}
	}
	for i, workload := range [...]string{"build", "sum", "lower", "upper", "add_and_sum"} {
		times := samples[i][:]
		sort.Float64s(times)
		fmt.Printf("fenwick\t%d\t4\t%s\tgevg/bit Go\t%.4f\t%d\n",
			n, workload, (times[1]+times[2])/2, reference[i].checksum)
	}
}

func main() {
	fmt.Println("group\tn\tbytes\tworkload\timplementation\tns\tchecksum")
	for _, n := range [...]int{4096, 1048576, 16777216, 100000000} {
		fenwickCases(n)
	}
}
