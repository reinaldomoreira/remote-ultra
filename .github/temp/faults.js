// TEMPORARY: faults that FAULT switches on, to see the account test fail
const fs = require('fs');
const edit = (f, pairs) => {
  let s = fs.readFileSync(f, 'utf8');
  for (const [a, b] of pairs) {
    if (s.split(a).length !== 2) throw new Error(`${f}: ${a}`);
    s = s.replace(a, () => b);
  }
  fs.writeFileSync(f, s);
};
const fault = (name) => `(std::getenv("FAULT") && std::string(std::getenv("FAULT")) == "${name}")`;
if (process.argv[2] === 'host') {
  edit('sunshine/src/remote_ultra/account.cpp', [
    ['x509 && list) {', `x509 && list && !${fault('host-does-not-pair')}) {`],
    ['const bool goes = std::ranges', `const bool goes = !${fault('host-keeps-client')} && std::ranges`],
    ['        rtsp_stream::terminate_sessions_by_cert(cert);', `        if (!${fault('host-keeps-stream')}) rtsp_stream::terminate_sessions_by_cert(cert);`],
  ]);
  edit('sunshine/src/remote_ultra/account.cpp', [[`is_leftover(client.uuid, der, list);\n        if (goes)`, `(!${fault('host-keeps-client')} && is_leftover(client.uuid, der, list));\n        if (goes)`]]);
} else {
  edit('moonlight-qt/app/backend/nvhttp.cpp', [
    ['    if (serverCert.isNull()) {\n        return;\n    }\n\n    connect(reply, &QNetworkReply::sslErrors', `    if (serverCert.isNull()) {\n        return;\n    }\n    if ${fault('client-trusts-any-certificate')} { connect(reply, &QNetworkReply::sslErrors, reply, [reply](const QList<QSslError>& errors) { reply->ignoreSslErrors(errors); }); return; }\n\n    connect(reply, &QNetworkReply::sslErrors`],
  ]);
  edit('moonlight-qt/app/remote_ultra/accounthosts.cpp', [
    ['computer->serverCert != certificate) {\n                return false;', `computer->serverCert != certificate && !${fault('client-replaces-certificate')}) {\n                return false;`],
  ]);
}
