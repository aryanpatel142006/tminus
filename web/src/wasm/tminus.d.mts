export interface TminusModule {
  HEAPF64: Float64Array;
  ccall(name: string, result: 'number' | 'string' | null, types?: ('number' | 'string')[], values?: (number | string)[]): any;
}
export default function make(options?: { locateFile?: (file: string) => string }): Promise<TminusModule>;
