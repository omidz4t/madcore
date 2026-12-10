use super::*;

#[test]
fn test_set_device_token() {
    let push_subscriber = PushSubscriber::new();
    assert_eq!(push_subscriber.device_token(), None);

    push_subscriber.set_device_token("some-token");
    let device_token = push_subscriber.device_token().unwrap();
    assert_eq!(device_token, "some-token");
}

#[test]
fn test_pad_device_token() {
    let apple_token = "0155b93b7eb867a0d8b7328b978bb15bf22f70867e39e168d03f199af9496894";
    assert_eq!(pad_device_token(apple_token).trim(), apple_token);
}

#[test]
fn test_encrypt_device_token() {
    let fcm_token = encrypt_device_token("fcm-chat.delta:c67DVcpVQN2rJHiSszKNDW:APA91bErcJV2b8qG0IT4aiuCqw6Al0_SbydSuz3V0CHBR1X7Fp8YzyvlpxNZIOGYVDFKejZGE1YiGSaqxmkr9ds0DuALmZNDwqIhuZWGKKrs3r7DTSkQ9MQ").unwrap();
    let fcm_beta_token = encrypt_device_token("fcm-chat.delta.beta:chu-GhZCTLyzq1XseJp3na:APA91bFlsfDawdszWTyOLbxBy7KeRCrYM-SBFqutebF5ix0EZKMuCFUT_Y7R7Ex_eTQG_LbOu3Ky_z5UlTMJtI7ufpIp5wEvsFmVzQcOo3YhrUpbiSVGIlk").unwrap();
    let apple_token =
        encrypt_device_token("0155b93b7eb867a0d8b7328b978bb15bf22f70867e39e168d03f199af9496894")
            .unwrap();

    assert_eq!(fcm_token.len(), fcm_beta_token.len());
    assert_eq!(apple_token.len(), fcm_token.len());
}
