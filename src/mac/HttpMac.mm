// mac — Bridge bounded synchronous requests to an ephemeral NSURLSession.
// A worker waits for delegate completion or cancellation. AppKit's main queue must remain free.

#include "platform/Http.h"
#include "NativeString.h"
#import <Security/Security.h>

@interface QGRequest : NSObject <NSURLSessionDataDelegate>
@property(nonatomic) BOOL loopback;
@property(nonatomic) BOOL redirects;
@property(nonatomic) size_t cap;
@property(nonatomic) qg::HttpFailure failure;
@property(nonatomic) NSInteger status;
@property(nonatomic) BOOL beganRequest;
@property(nonatomic, strong) NSMutableData* bytes;
@property(nonatomic, strong) dispatch_semaphore_t done;
@end

@implementation QGRequest

- (void)URLSession:(NSURLSession*)session
                          task:(NSURLSessionTask*)task
    willPerformHTTPRedirection:(NSHTTPURLResponse*)response
                    newRequest:(NSURLRequest*)request
             completionHandler:(void (^)(NSURLRequest*))complete {
    complete(self.redirects && request.URL.scheme &&
                     [request.URL.scheme caseInsensitiveCompare:@"https"] == NSOrderedSame
                 ? request
                 : nil);
}

- (void)URLSession:(NSURLSession*)session
    didReceiveChallenge:(NSURLAuthenticationChallenge*)challenge
      completionHandler:(void (^)(NSURLSessionAuthChallengeDisposition, NSURLCredential*))complete {
    NSURLProtectionSpace* space = challenge.protectionSpace;
    if (![space.authenticationMethod isEqual:NSURLAuthenticationMethodServerTrust]) {
        complete(NSURLSessionAuthChallengeRejectProtectionSpace, nil);
        return;
    }
    SecTrustRef trust = space.serverTrust;
    if (self.loopback && [space.host isEqual:@"127.0.0.1"] && trust) {
        // Trust the local daemon's signing certificate only for this connection. Keep its TLS name/date policy.
        NSArray* chain = CFBridgingRelease(SecTrustCopyCertificateChain(trust));
        if (chain.count &&
            SecTrustSetAnchorCertificates(trust, (__bridge CFArrayRef) @[ chain.lastObject ]) == errSecSuccess &&
            SecTrustSetAnchorCertificatesOnly(trust, true) == errSecSuccess &&
            SecTrustEvaluateWithError(trust, nullptr)) {
            complete(NSURLSessionAuthChallengeUseCredential, [NSURLCredential credentialForTrust:trust]);
            return;
        }
    }
    complete(NSURLSessionAuthChallengePerformDefaultHandling, nil);
}

- (void)URLSession:(NSURLSession*)session
              dataTask:(NSURLSessionDataTask*)task
    didReceiveResponse:(NSURLResponse*)response
     completionHandler:(void (^)(NSURLSessionResponseDisposition))complete {
    self.status = [(NSHTTPURLResponse*)response statusCode];
    if (self.status < 200 || self.status >= 300) {
        complete(NSURLSessionResponseCancel);
    } else if (self.cap && response.expectedContentLength > static_cast<int64_t>(self.cap)) {
        self.failure = qg::HttpFailure::InvalidResponse;
        complete(NSURLSessionResponseCancel);
    } else
        complete(NSURLSessionResponseAllow);
}

- (void)URLSession:(NSURLSession*)session dataTask:(NSURLSessionDataTask*)task didReceiveData:(NSData*)data {
    if (data.length > self.cap - self.bytes.length) {
        self.failure = qg::HttpFailure::InvalidResponse;
        [task cancel];
    } else if (self.failure == qg::HttpFailure::None)
        [self.bytes appendData:data];
}

- (void)URLSession:(NSURLSession*)session
                          task:(NSURLSessionTask*)task
    didFinishCollectingMetrics:(NSURLSessionTaskMetrics*)metrics {
    for (NSURLSessionTaskTransactionMetrics* transaction in metrics.transactionMetrics) {
        if (transaction.requestStartDate) {
            self.beganRequest = YES;
            break;
        }
    }
}

- (void)URLSession:(NSURLSession*)session task:(NSURLSessionTask*)task didCompleteWithError:(NSError*)error {
    if (error && self.failure == qg::HttpFailure::None) {
        const auto timedOut = [error.domain isEqualToString:NSURLErrorDomain] && error.code == NSURLErrorTimedOut;
        // CFNetwork can report a silent loopback port as timed out while opening the connection.
        // Only a request that reached the send phase can have stalled waiting for the daemon.
        const auto awaitingResponse = self.beganRequest || task.countOfBytesSent > 0 || self.status > 0;
        self.failure =
            timedOut && (!self.loopback || awaitingResponse) ? qg::HttpFailure::Timeout : qg::HttpFailure::Network;
    }
    dispatch_semaphore_signal(self.done);
}

@end

namespace qg {
namespace {
NSURL* endpoint(const wchar_t* host, unsigned short port, bool tls, const std::wstring& path) {
    if (!port || !path.starts_with(L'/')) return nil;
    NSURLComponents* url = [[NSURLComponents alloc] init];
    url.scheme = tls ? @"https" : @"http";
    url.host = stringValue(host);
    url.port = @(port);
    const auto query = path.find(L'?');
    url.percentEncodedPath = stringValue(std::wstring_view(path).substr(0, query));
    if (query != path.npos) url.percentEncodedQuery = stringValue(std::wstring_view(path).substr(query + 1));
    return url.URL;
}

RawHttpReply request(NSURL* url, bool local, const std::wstring& headers, const std::string& body,
                     CancelToken stop, bool redirects, size_t cap, int timeout, int64_t budget) {
    @autoreleasepool {
        if (stop.stop_requested()) return RawHttpReply::failed(HttpFailure::Cancelled);
        if (!url) return {};
        NSMutableURLRequest* req = [NSMutableURLRequest requestWithURL:url];
        [req setValue:@"QuotaGadget/1" forHTTPHeaderField:@"User-Agent"];
        if (cap == 0)
            req.HTTPMethod = @"HEAD";
        else if (!body.empty()) {
            req.HTTPMethod = @"POST";
            req.HTTPBody = [NSData dataWithBytes:body.data() length:body.size()];
        }
        for (NSString* line in [stringValue(headers) componentsSeparatedByString:@"\r\n"]) {
            if (!line.length) continue;
            const NSRange separator = [line rangeOfString:@":"];
            if (separator.location == NSNotFound) return {};
            NSString* value = [[line substringFromIndex:NSMaxRange(separator)]
                stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
            [req setValue:value forHTTPHeaderField:[line substringToIndex:separator.location]];
        }
        NSURLSessionConfiguration* config = NSURLSessionConfiguration.ephemeralSessionConfiguration;
        config.waitsForConnectivity = NO;
        config.HTTPShouldSetCookies = NO;
        config.HTTPCookieStorage = nil;
        config.URLCredentialStorage = nil;
        config.URLCache = nil;
        config.timeoutIntervalForRequest = timeout / 1000.;
        config.timeoutIntervalForResource = budget / 1000.;
        if (local) config.connectionProxyDictionary = @{};
        QGRequest* state = [[QGRequest alloc] init];
        state.loopback = local;
        state.cap = cap;
        state.redirects = redirects;
        state.done = dispatch_semaphore_create(0);
        state.bytes = [NSMutableData data];
        NSURLSession* session = [NSURLSession sessionWithConfiguration:config delegate:state delegateQueue:nil];
        NSURLSessionDataTask* task = [session dataTaskWithRequest:req];
        [task resume];
        const auto until = steadyMillis() + budget;
        while (dispatch_semaphore_wait(state.done, dispatch_time(DISPATCH_TIME_NOW, 25 * NSEC_PER_MSEC))) {
            if (stop.stop_requested() || steadyMillis() >= until) {
                [session invalidateAndCancel];
                return RawHttpReply::failed(stop.stop_requested() ? HttpFailure::Cancelled : HttpFailure::Timeout);
            }
        }
        [session finishTasksAndInvalidate];
        if (stop.stop_requested()) return RawHttpReply::failed(HttpFailure::Cancelled);
        RawHttpReply reply;
        reply.status = static_cast<unsigned long>(state.status);
        if (reply.status && (reply.status < 200 || reply.status >= 300)) return reply;
        if (state.failure != HttpFailure::None) return RawHttpReply::failed(state.failure);
        if (cap == 0)
            reply.finalUrl = task.response.URL.absoluteString.UTF8String ?: "";
        else if (state.bytes.length)
            reply.body.assign(static_cast<const char*>(state.bytes.bytes), state.bytes.length);
        return reply;
    }
}
} // namespace

RawHttpReply httpsGetRaw(std::wstring_view url, const std::wstring& headers, size_t cap, CancelToken stop,
                         int timeout, int64_t budget) {
    if (!url.starts_with(L"https://")) return {};
    return request([NSURL URLWithString:stringValue(url)], false, headers, {}, stop, true, cap, timeout, budget);
}

HttpReply httpsRequest(const wchar_t* host, const std::wstring& path, const std::wstring& headers,
                       const std::string& body, CancelToken stop) {
    return request(endpoint(host, 443, true, path), false, headers, body, stop, false, 4 * 1024 * 1024, 8000,
                   20000)
        .json();
}

HttpReply loopbackRequest(unsigned short port, bool tls, const std::wstring& path, const std::wstring& headers,
                          const std::string& body, CancelToken stop) {
    return request(endpoint(L"127.0.0.1", port, tls, path), true, headers, body, stop, false, 4 * 1024 * 1024,
                   1500, 4000)
        .json();
}
} // namespace qg
